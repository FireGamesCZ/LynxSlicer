#include "LynxSettingsTabs.hpp"

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Notebook.hpp"
#include "ParamsDialog.hpp" // Filamentinformation
#include "ParamsPanel.hpp"
#include "PresetComboBoxes.hpp"
#include "Widgets/StaticBox.hpp"
#include "wxExtensions.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "I18N.hpp"
#include "Event.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"

#include <wx/bookctrl.h>
#include <wx/colour.h>
#include <wx/event.h>
#include <wx/gdicmn.h>
#include <wx/panel.h>
#include <wx/tglbtn.h>
#include <wx/sizer.h>
#include <wx/window.h>

namespace Slic3r { namespace GUI {

void LynxSettingsTabs::create(MainFrame& frame, Notebook* tabs)
{
    m_frame = &frame;
    m_tabs  = tabs;
    // Built on the frame on purpose, then moved into the book: a Notebook parent would give a ParamsPanel the sidebar's
    // Process top bar, which these pages must not have.
    m_print_panel = new ParamsPanel(&frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBK_LEFT | wxTAB_TRAVERSAL);
    m_print_panel->Reparent(tabs);
    m_filament_panel = new ParamsPanel(&frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBK_LEFT | wxTAB_TRAVERSAL);
    m_filament_panel->Reparent(tabs);
    m_printer_panel = new ParamsPanel(&frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBK_LEFT | wxTAB_TRAVERSAL);
    m_printer_panel->Reparent(tabs);
}

void LynxSettingsTabs::add_page()
{
    m_print_panel->rebuild_panels();
    m_tabs->AddPage(TAB_ID_PRINT_SETTINGS, m_print_panel, _L("Print settings"));
    m_filament_panel->rebuild_panels();
    // No icon: the teal spool would vanish on the teal selected tab.
    m_tabs->AddPage(TAB_ID_FILAMENTS, m_filament_panel, _L("Filaments"));
    m_printer_panel->rebuild_panels();
    m_tabs->AddPage(TAB_ID_PRINTERS, m_printer_panel, _L("Printers"));
}

bool LynxSettingsTabs::print_page_shown() const
{
    return m_tabs && m_tabs->GetCurrentPage() == m_print_panel;
}

bool LynxSettingsTabs::is_settings_page(wxWindow* page) const
{
    return page != nullptr && (page == m_print_panel || page == m_filament_panel || page == m_printer_panel);
}

bool LynxSettingsTabs::printer_page_shown() const
{
    return m_tabs && m_tabs->GetCurrentPage() == m_printer_panel;
}

void LynxSettingsTabs::on_page_changed(wxWindow* page)
{
    if (!is_settings_page(page))
        return;
    if (page == m_printer_panel) {
        m_initial_multi_bed_types = supports_multiple_bed_types();
        m_printer_panel->OnActivate();
        return;
    }
    if (page == m_print_panel) {
        m_print_panel->OnActivate();
        return;
    }
    if (Tab* tab = wxGetApp().get_tab(Preset::TYPE_FILAMENT))
        tab->set_just_edit(!m_editing_filament_id.empty());
    wxGetApp().sidebar().begin_filament_edit();
    m_filament_panel->OnActivate();
}

// Leaving the Filaments tab is refused while its temperature pairs are unsafe and the user goes back.
bool LynxSettingsTabs::on_page_changing(wxWindow* old_page)
{
    Tab* tab        = old_page == m_filament_panel ? wxGetApp().get_tab(Preset::TYPE_FILAMENT) : nullptr;
    m_leave_vetoed  = tab && !tab->validate_filament_temperature_pairs();
    return !m_leave_vetoed;
}

// A settings page was left: ends its edit, as closing the settings dialog did. Runs after the switch, so a
// switch another handler vetoes (the Device tab without the network plug-in) leaves the edit as it was.
void LynxSettingsTabs::on_page_left(wxWindow* old_page)
{
    if (old_page == m_printer_panel) {
        // Normalize once the switch is done: it can open a modal.
        if (m_initial_multi_bed_types != supports_multiple_bed_types())
            wxGetApp().CallAfter([] { if (Plater* plater = wxGetApp().plater()) plater->normalize_bed_types(true); });
        wxGetApp().sidebar().finish_param_edit();
    } else if (old_page == m_print_panel) {
        wxGetApp().sidebar().finish_param_edit();
    } else if (old_page == m_filament_panel) {
        finish_filament_edit();
        wxGetApp().sidebar().finish_param_edit();
    }
}

bool LynxSettingsTabs::preview_page_selected() const
{
    return m_tabs != nullptr && m_tabs->GetSelectedPageName() == TAB_ID_PREVIEW;
}

void LynxSettingsTabs::select_view(bool preview)
{
    if (!m_tabs)
        return;
    const wxString page = preview ? TAB_ID_PREVIEW : TAB_ID_PREPARE;
    // The page is already selected, so no page change follows: the canvas can differ from it (a refused Preview, a
    // declined slice), and the switch then sets the canvas as entering the page does, after the checks a click on
    // the Prepare button makes.
    if (m_tabs->GetSelectedPageName() == page) {
        if (preview || m_frame->prepare_entry_allowed())
            m_frame->show_plater_view(page);
        return;
    }
    // The tab bar's own click event, so leaving a G-code-only project asks as the Prepare button does.
    wxCommandEvent evt(wxCUSTOMEVT_NOTEBOOK_SEL_CHANGED);
    evt.SetId(m_tabs->FindPageByName(page));
    wxPostEvent(m_tabs, evt);
}

void LynxSettingsTabs::hide_preview_button()
{
    const int preview = m_tabs->FindPageByName(TAB_ID_PREVIEW);
    if (preview != wxNOT_FOUND)
        m_tabs->GetBtnsListCtrl()->GetBtnsSizer()->Hide(size_t(preview));
}

void LynxSettingsTabs::on_view_changed(const wxString& page)
{
    if (page != TAB_ID_PREVIEW)
        return;
    // The book highlights the Preview button after this event; the hidden one must not leave the tab bar looking unselected.
    m_frame->CallAfter([this] {
        const int prepare = m_tabs->FindPageByName(TAB_ID_PREPARE);
        if (m_tabs->GetSelectedPageName() == TAB_ID_PREVIEW && prepare != wxNOT_FOUND)
            m_tabs->GetBtnsListCtrl()->SetSelection(prepare);
    });
}

void LynxSettingsTabs::update_mode()
{
    if (m_print_panel)
        m_print_panel->update_mode();
    if (m_filament_panel)
        m_filament_panel->update_mode();
    if (m_printer_panel)
        m_printer_panel->update_mode();
}

void LynxSettingsTabs::msw_rescale()
{
    m_print_panel->msw_rescale();
    m_filament_panel->msw_rescale();
    m_printer_panel->msw_rescale();
}


StaticBox* LynxSettingsTabs::create_print_preset_row(wxWindow* parent, PlaterPresetComboBox*& combo, ScalableButton*& edit_btn)
{
    auto* row = new StaticBox(parent);
    row->SetCornerRadius(row->FromDIP(6));
    row->SetBorderColor(wxColour("#DBDBDB"));
    row->SetMinSize(row->FromDIP(wxSize(-1, 36)));
    combo = new PlaterPresetComboBox(row, Preset::TYPE_PRINT);
    combo->edit_btn->Hide(); // the row has its own edit button; the combo's own is shown outside Linux and never laid out
    combo->SetBorderWidth(0);
    combo->SetMaxSize(wxSize(-1, row->FromDIP(30)));
    auto* sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(combo, 1, wxALIGN_CENTER_VERTICAL | wxALL, row->FromDIP(2));
    // Own button: the combo's one is hidden on Linux.
    edit_btn = new ScalableButton(row, wxID_ANY, "edit");
    edit_btn->SetToolTip(_L("Click to edit preset"));
    edit_btn->Bind(wxEVT_BUTTON, [combo](wxCommandEvent&) { combo->switch_to_tab(); });
    sizer->Add(edit_btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, row->FromDIP(6));
    row->SetSizer(sizer);
    return row;
}

bool LynxSettingsTabs::supports_multiple_bed_types()
{
    // Bambu profiles support multiple bed types even when this option is unset.
    auto& preset_bundle = *wxGetApp().preset_bundle;
    return preset_bundle.is_bbl_vendor() || preset_bundle.printers.get_edited_preset().config.opt_bool("support_multi_bed_types");
}

// Ends an edit opened from the Edit Filament dialog, which then reopens.
void LynxSettingsTabs::finish_filament_edit()
{
    if (m_editing_filament_id.empty())
        return;
    if (Tab* tab = wxGetApp().get_tab(Preset::TYPE_FILAMENT))
        tab->set_just_edit(false);
    Filamentinformation* filament_info = new Filamentinformation();
    filament_info->filament_id         = m_editing_filament_id;
    wxQueueEvent(wxGetApp().plater(), new SimpleEvent(EVT_MODIFY_FILAMENT, filament_info));
    m_editing_filament_id.clear();
}

}} // namespace Slic3r::GUI
