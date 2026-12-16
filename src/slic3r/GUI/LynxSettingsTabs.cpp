#include "LynxSettingsTabs.hpp"

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Notebook.hpp"
#include "ParamsDialog.hpp" // Filamentinformation
#include "ParamsPanel.hpp"
#include "PresetComboBoxes.hpp"
#include "Widgets/StaticBox.hpp"
#include "Widgets/SwitchButton.hpp"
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

// The colour of the tab bar (ButtonsListCtrl), which the switch is reparented into.
static wxColour tab_bar_colour()
{
#ifdef __APPLE__
    return wxColour("#3B4446");
#else
    return wxColour("#2D2D30");
#endif
}

wxWindow* LynxSettingsTabs::create_view_switch(MainFrame& frame, wxWindow* parent)
{
    m_view_panel = new wxPanel(parent);
    m_view_panel->SetBackgroundColour(tab_bar_colour());
    m_view_panel->Hide(); // on_view_changed shows it on Prepare and Preview
    m_view_switch = new SwitchButton(m_view_panel);
    m_view_switch->SetMaxSize({parent->FromDIP(120), -1}); // Rescale() needs a width limit
    // TRN 3D view of the plate, as opposed to the sliced preview
    m_view_switch->SetLabels(_L("3D"), _L("Preview")); // left (off) is the 3D view
    auto* sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(m_view_switch, 0, wxALIGN_CENTER_VERTICAL);
    m_view_panel->SetSizerAndFit(sizer);
    // Goes through the tab bar's own click event, so leaving a G-code-only project asks as the Prepare button does.
    m_view_switch->Bind(wxEVT_TOGGLEBUTTON, [this, &frame](wxCommandEvent& e) {
        if (!m_tabs)
            return;
        e.Skip(); // SwitchButton's own handler redraws the bitmap
        wxCommandEvent evt(wxCUSTOMEVT_NOTEBOOK_SEL_CHANGED);
        evt.SetId(m_tabs->FindPageByName(e.IsChecked() ? TAB_ID_PREVIEW : TAB_ID_PREPARE));
        wxPostEvent(m_tabs, evt);
        // A refused switch leaves the page as it was; put the switch back.
        frame.CallAfter([this] { if (m_tabs) on_view_changed(m_tabs->GetSelectedPageName()); });
    });
    return m_view_panel;
}

void LynxSettingsTabs::hide_preview_button()
{
    const int preview = m_tabs->FindPageByName(TAB_ID_PREVIEW);
    if (preview != wxNOT_FOUND)
        m_tabs->GetBtnsListCtrl()->GetBtnsSizer()->Hide(size_t(preview));
}

void LynxSettingsTabs::on_view_changed(const wxString& page)
{
    const bool on_preview = page == TAB_ID_PREVIEW;
    const bool shown      = on_preview || page == TAB_ID_PREPARE;
    if (m_view_switch) {
        m_view_switch->SetValue(on_preview);
        if (m_view_panel->IsShown() != shown) {
            m_view_panel->Show(shown);
            m_view_panel->GetParent()->Layout();
            m_frame->fit_tab_labels();
        }
    }
    if (!on_preview)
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
    if (m_view_switch) {
        m_view_panel->SetBackgroundColour(tab_bar_colour());
        m_view_switch->SetMaxSize({m_view_panel->FromDIP(120), -1});
        m_view_switch->Rescale();
        m_view_panel->GetSizer()->Fit(m_view_panel);
    }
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
