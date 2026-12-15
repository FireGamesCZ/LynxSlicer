#include "LynxSettingsTabs.hpp"

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Notebook.hpp"
#include "ParamsDialog.hpp" // Filamentinformation
#include "ParamsPanel.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "I18N.hpp"
#include "Event.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"

#include <wx/bookctrl.h>
#include <wx/event.h>

namespace Slic3r { namespace GUI {

void LynxSettingsTabs::create(MainFrame& frame, Notebook* tabs)
{
    m_frame = &frame;
    m_tabs  = tabs;
    // Built on the frame on purpose, then moved into the book: a Notebook parent would give a ParamsPanel the sidebar's
    // Process top bar, which these pages must not have.
    m_filament_panel = new ParamsPanel(&frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBK_LEFT | wxTAB_TRAVERSAL);
    m_filament_panel->Reparent(tabs);
    m_printer_panel = new ParamsPanel(&frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBK_LEFT | wxTAB_TRAVERSAL);
    m_printer_panel->Reparent(tabs);
}

void LynxSettingsTabs::add_page()
{
    m_filament_panel->rebuild_panels();
    // No icon: the teal spool would vanish on the teal selected tab.
    m_tabs->AddPage(TAB_ID_FILAMENTS, m_filament_panel, _L("Filaments"));
    m_printer_panel->rebuild_panels();
    m_tabs->AddPage(TAB_ID_PRINTERS, m_printer_panel, _L("Printers"));
}

bool LynxSettingsTabs::is_settings_page(wxWindow* page) const
{
    return page != nullptr && (page == m_filament_panel || page == m_printer_panel);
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
    } else if (old_page == m_filament_panel) {
        finish_filament_edit();
        wxGetApp().sidebar().finish_param_edit();
    }
}

void LynxSettingsTabs::update_mode()
{
    if (m_filament_panel)
        m_filament_panel->update_mode();
    if (m_printer_panel)
        m_printer_panel->update_mode();
}

void LynxSettingsTabs::msw_rescale()
{
    m_filament_panel->msw_rescale();
    m_printer_panel->msw_rescale();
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
