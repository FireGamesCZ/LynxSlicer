#pragma once

class wxWindow;
class Notebook;

namespace Slic3r { namespace GUI {

class MainFrame;
class ParamsPanel;

// The settings pages hosted as main-window tabs: for now the Filaments page, which hosts TabFilament.
class LynxSettingsTabs
{
public:
    // Builds the page's panel; add_page() puts it into the book once the tabs are built.
    void create(MainFrame& frame, Notebook* tabs);
    void add_page();

    ParamsPanel* filament_panel() const { return m_filament_panel; }
    bool         is_settings_page(wxWindow* page) const;

    // The tab book switched to `page`: starts the edit when it is a settings page.
    void on_page_changed(wxWindow* page);
    // The tab book is leaving `old_page`: false when the leave is vetoed.
    bool on_page_changing(wxWindow* old_page);

    void update_mode();
    void msw_rescale();
    void sys_color_changed() { msw_rescale(); }

    void finish_filament_edit();

private:
    MainFrame*   m_frame{nullptr};
    Notebook*    m_tabs{nullptr};
    ParamsPanel* m_filament_panel{nullptr};
};

}} // namespace Slic3r::GUI
