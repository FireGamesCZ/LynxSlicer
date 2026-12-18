#pragma once

#include <string>
#include <utility>

#include <wx/string.h>

class wxWindow;
class Notebook;
class StaticBox;
class ScalableButton;

namespace Slic3r { namespace GUI {

class MainFrame;
class ParamsPanel;
class PlaterPresetComboBox;

// The settings pages hosted as main-window tabs: the Print settings, Filaments and Printers pages, which host TabPrint, TabFilament and TabPrinter.
class LynxSettingsTabs
{
public:
    // Builds the page's panel; add_page() puts it into the book once the tabs are built.
    void create(MainFrame& frame, Notebook* tabs);
    void add_page();

    ParamsPanel* print_panel() const { return m_print_panel; }
    ParamsPanel* filament_panel() const { return m_filament_panel; }
    ParamsPanel* printer_panel() const { return m_printer_panel; }
    bool         printer_page_shown() const;
    bool         print_page_shown() const;
    bool         is_settings_page(wxWindow* page) const;

    // The tab book switched to `page`: starts the edit when it is a settings page.
    void on_page_changed(wxWindow* page);
    // The tab book is leaving `old_page`: false when the leave is vetoed.
    bool on_page_changing(wxWindow* old_page);
    // The tab book has left `old_page` (the switch was not vetoed).
    void on_page_left(wxWindow* old_page);
    // The last on_page_changing vetoed leaving a settings page (not a veto by the page being entered).
    bool leave_vetoed() const { return m_leave_vetoed; }

    // The merged Prepare tab: Prepare's button stands for both pages and the Preview button is hidden;
    // `hide_preview_button()` runs once both pages are in the book. The 3D | Preview switch is in the canvas.
    // Switches to the Preview (or Prepare) page as a click on its tab button would, so the G-code-only veto applies.
    void          select_view(bool preview);
    // The Preview page is selected; the canvas can still show 3D (a refused Preview check, a declined slice).
    bool          preview_page_selected() const;
    void          hide_preview_button();
    // The tab book is on the page named `page`: keeps Prepare's button highlighted on Preview.
    void          on_view_changed(const wxString& page);

    void update_mode();
    void msw_rescale();
    void sys_color_changed() { msw_rescale(); }

    void finish_filament_edit();
    void set_editing_filament_id(std::string id) { m_editing_filament_id = std::move(id); }

    static bool supports_multiple_bed_types();

    // The sidebar's process preset row (bordered box with the selector and its edit button); `combo` is the selector.
    static StaticBox* create_print_preset_row(wxWindow* parent, PlaterPresetComboBox*& combo, ScalableButton*& edit_btn);

private:
    MainFrame*   m_frame{nullptr};
    Notebook*    m_tabs{nullptr};
    ParamsPanel* m_print_panel{nullptr};
    ParamsPanel* m_filament_panel{nullptr};
    ParamsPanel* m_printer_panel{nullptr};
    // The multi-bed-type capability when the Printers page was entered; a change is normalised on leaving.
    bool         m_initial_multi_bed_types{false};
    bool         m_leave_vetoed{false};
    std::string  m_editing_filament_id;
};

}} // namespace Slic3r::GUI
