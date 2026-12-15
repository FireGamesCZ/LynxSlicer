#include "LynxSettingsTabs.hpp"

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Notebook.hpp"
#include "ParamsDialog.hpp"
#include "ParamsPanel.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "I18N.hpp"
#include "libslic3r/Preset.hpp"

#include <wx/bookctrl.h>

namespace Slic3r { namespace GUI {

void LynxSettingsTabs::create(MainFrame& frame, Notebook* tabs)
{
    m_frame = &frame;
    m_tabs  = tabs;
    // Built on the frame, then moved into the book: a Notebook parent gives a ParamsPanel the sidebar's Process top bar.
    m_filament_panel = new ParamsPanel(&frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBK_LEFT | wxTAB_TRAVERSAL);
    m_filament_panel->Reparent(tabs);
}

void LynxSettingsTabs::add_page()
{
    m_filament_panel->rebuild_panels();
    // No icon: the teal spool would vanish on the teal selected tab.
    m_tabs->AddPage(TAB_ID_FILAMENTS, m_filament_panel, _L("Filaments"));
}

bool LynxSettingsTabs::is_settings_page(wxWindow* page) const
{
    return page != nullptr && page == m_filament_panel;
}

void LynxSettingsTabs::on_page_changed(wxWindow* page)
{
    if (!is_settings_page(page))
        return;
    wxGetApp().sidebar().begin_filament_edit();
    m_filament_panel->OnActivate();
}

// Leaving the Filaments tab ends the edit, as closing the settings dialog does.
bool LynxSettingsTabs::on_page_changing(wxWindow* old_page)
{
    if (!is_settings_page(old_page))
        return true;
    if (Tab* tab = wxGetApp().get_tab(Preset::TYPE_FILAMENT); tab && !tab->validate_filament_temperature_pairs())
        return false;
    finish_filament_edit();
    wxGetApp().sidebar().finish_param_edit();
    return true;
}

void LynxSettingsTabs::update_mode()
{
    if (m_filament_panel)
        m_filament_panel->update_mode();
}

void LynxSettingsTabs::msw_rescale() { m_filament_panel->msw_rescale(); }


void LynxSettingsTabs::finish_filament_edit() { m_frame->m_param_dialog->finish_filament_edit(); }

}} // namespace Slic3r::GUI
