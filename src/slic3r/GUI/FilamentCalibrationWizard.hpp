#pragma once

#include <array>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <wx/panel.h>
#include <wx/simplebook.h>
#include <wx/stattext.h>
#include <wx/weakref.h>

#include "GUI_Utils.hpp"
#include "calib_dlg.hpp"
#include "libslic3r/FilamentCalibration.hpp"
#include "libslic3r/Preset.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/ComboBox.hpp"
#include "Widgets/DialogButtons.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/TextInput.hpp"

namespace Slic3r { namespace GUI {

class Tab;

// A modeless window that walks through the filament calibration steps of lynx/docs/calibration.md: a list of the
// steps on the left and one page per step on the right, explaining the test and taking its range and its result.
class FilamentCalibrationWizard : public DPIDialog
{
public:
    // Opens the window, or brings the open one to the front.
    static void show(wxWindow* parent);
    // Re-applies the theme to the cached window, if it was ever opened.
    static void sys_color_changed();

protected:
    void on_dpi_changed(const wxRect& suggested_rect) override;
    void on_sys_color_changed() override;

private:
    explicit FilamentCalibrationWizard(wxWindow* parent);

    wxPanel* create_page(FilamentCalibStep step);
    void     select_step(size_t index);
    void     refresh_filament();
    void     refresh_all();
    void     start_test(FilamentCalibStep step);
    void     apply_result(FilamentCalibStep step);
    bool     resolve_tabs(std::map<Preset::Type, Tab*>& tabs);
    bool     restore_originals(const std::map<Preset::Type, Tab*>& tabs, const std::set<std::pair<Preset::Type, std::string>>& keep,
                               const std::vector<std::pair<std::string, std::string>>* result);
    void     restore_test_settings();
    void     update_restore_button(); // also the Save buttons
    void     relayout_page();
    bool     has_filament_originals(const std::string& preset) const;
    bool     other_test_in_filament_tab(const std::string& target) const;
    void     warn_other_test_set_up();

    std::unique_ptr<CalibFilamentSelector> m_filament;
    Label*                                 m_filament_name{nullptr};
    wxSimplebook*                          m_book{nullptr};
    DialogButtons*                         m_buttons{nullptr};
    std::vector<Button*>                   m_step_buttons;
    std::vector<Label*>                    m_texts;
    std::vector<TextInput*>                m_inputs;
    // The start, end and step fields of the steps that have a test range.
    std::map<FilamentCalibStep, std::array<TextInput*, 3>  /* the step is null for the temperature */> m_ranges;
    size_t                                 m_current{0};
    ::ComboBox*                            m_flow_combo{nullptr};
    std::vector<Button*>                   m_page_buttons;
    // The start, end and step each step's range fields were last filled with; a step is refilled only when its suggestion differs.
    std::map<FilamentCalibStep, std::array<double, 3>> m_filled;
    std::map<FilamentCalibStep, Button*>               m_start_buttons;
    std::map<FilamentCalibStep, Label*>                m_ready;
    std::map<FilamentCalibStep, std::vector<TextInput*>> m_result_inputs;
    std::map<FilamentCalibStep, Label*>                m_results;      // what Apply wrote
    std::map<FilamentCalibStep, Button*>               m_save_buttons;
    // The pressure advance page: the test and the Bambu pointer, one of them shown.
    wxPanel*                               m_pa_page{nullptr};
    wxPanel*                               m_pa_normal{nullptr};
    wxPanel*                               m_pa_bbl{nullptr};
    Button*                                m_restore_button{nullptr};
    bool                                   m_busy{false}; // Apply or Restore is running
    // The slot and the filament preset Apply wrote each step's result to, which its Save preset saves.
    struct Applied
    {
        int         slot{0};
        std::string preset;
    };
    std::map<FilamentCalibStep, Applied> m_applied;

    // What a step's last test was started with, for step 4: the params result_values needs and the values the test
    // overwrites is kept in m_originals.
    struct TestRun
    {
        Calib_Params                       params;
        std::string                        filament_preset; // the preset of the slot the test printed with
        int                                slot{0};         // 0-based filament slot
        std::string                        printer_preset;  // the edited printer preset the test was created for
    };
    std::map<FilamentCalibStep, TestRun> m_runs;
    // The values of the keys the tests overwrite (test_side_effect_keys) as they were before the first test that touched
    // them, serialized, by preset type, preset name and key. Only the restore of step 4 clears it, so it holds the true originals.
    std::map<std::tuple<Preset::Type, std::string, std::string>, std::string> m_originals;
};

}} // namespace Slic3r::GUI
