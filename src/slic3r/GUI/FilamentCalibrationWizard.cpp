#include "FilamentCalibrationWizard.hpp"

#include <algorithm>
#include <iterator>
#include <exception>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <string>
#include <wx/sizer.h>
#include <wx/valtext.h>

#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"
#include "MsgDialog.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "format.hpp"
#include "Operations/Outcome.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/calib.hpp"
#include "libslic3r/Config.hpp"
#include "Widgets/StateColor.hpp"

namespace Slic3r { namespace GUI {

namespace {

constexpr FilamentCalibStep k_steps[] = {FilamentCalibStep::Temperature,     FilamentCalibStep::MaxFlowrate, FilamentCalibStep::FlowRatio,
                                         FilamentCalibStep::PressureAdvance, FilamentCalibStep::Retraction,  FilamentCalibStep::Cooling,
                                         FilamentCalibStep::SpeedProfile,    FilamentCalibStep::CheckPrint};

wxWeakRef<FilamentCalibrationWizard> s_wizard;

wxString step_title(FilamentCalibStep step)
{
    switch (step) {
    case FilamentCalibStep::Temperature: return _L("Temperature");
    case FilamentCalibStep::MaxFlowrate: return _L("Max flowrate");
    case FilamentCalibStep::FlowRatio: return _L("Flow ratio (YOLO)");
    case FilamentCalibStep::PressureAdvance: return _L("Pressure advance");
    case FilamentCalibStep::Retraction: return _L("Retraction");
    case FilamentCalibStep::Cooling: return _L("Cooling");
    case FilamentCalibStep::SpeedProfile: return _L("Speed profile");
    default: return _L("Check print");
    }
}

// What the test shows and what to look for, one paragraph each.
std::vector<wxString> step_text(FilamentCalibStep step)
{
    switch (step) {
    case FilamentCalibStep::Temperature:
        return {_L("The temperature tower prints blocks from the hottest to the coldest temperature."),
                _L("Look for clean bridges and overhangs, layers that do not split by hand and little stringing. For speed, take the upper "
                   "end of what still looks good."),
                _L("Enter the temperature of the best block. The first layer gets 5 ℃ more.")};
    case FilamentCalibStep::MaxFlowrate:
        return {_L("The tower raises the volumetric speed with its height, one step per millimeter."),
                _L("Look for the height where the walls get gaps, rough matte patches or thin lines."),
                _L("Enter that height. The max volumetric speed of the filament becomes 90 percent of the speed at that height.")};
    case FilamentCalibStep::FlowRatio:
        return {_L("One print with blocks labelled from -0.05 to +0.05 in steps of 0.01, each printed with a different flow ratio."),
                _L("Look for the block with the smoothest top surface, without gaps and without ridges."),
                _L("Choose its label. It is added to the current flow ratio of the filament.")};
    case FilamentCalibStep::PressureAdvance:
        return {_L("The pattern prints corners with a rising pressure advance."),
                _L("Look for sharp corners without a bulge and without a gap."),
                _L("Enter the pressure advance of the best line.")};
    case FilamentCalibStep::Retraction:
        return {_L("The tower changes the retraction length with its height."),
                _L("Look for the shortest length that leaves no strings."),
                _L("Enter that length.")};
    case FilamentCalibStep::Cooling:
        return {_L("Print a model with overhangs of 30 to 70 degrees at full speed."),
                _L("Drooping overhangs need more fan, weak layers need less. PETG and ABS want less fan than PLA."),
                _L("Enter the fan speeds for this filament.")};
    case FilamentCalibStep::SpeedProfile:
        return {_L("Set the inner walls and the infill to the top speed of the printer, and the outer wall to about 200 mm/s on a fast printer."),
                _L("Look for ringing or uneven lines on the outer wall. These speeds belong to the process preset, not to the filament.")};
    default:
        return {_L("Print a real part and a Benchy for comparison, and check the surface, the dimensions and the strength."),
                _L("If the surface is not good enough, slow down the outer wall first, then lower the max volumetric speed by 1 to 2 mm³/s.")};
    }
}

wxString range_unit(FilamentCalibStep step)
{
    switch (step) {
    case FilamentCalibStep::Temperature: return _L("℃" /* °C */);
    case FilamentCalibStep::MaxFlowrate: return _L("mm³/s");
    case FilamentCalibStep::Retraction: return _L("mm");
    default: return wxString();
    }
}

struct ResultInput
{
    wxString label, unit;
};

std::vector<ResultInput> result_inputs(FilamentCalibStep step)
{
    switch (step) {
    case FilamentCalibStep::Temperature: return {{_L("Best temperature:"), _L("℃" /* °C */)}};
    case FilamentCalibStep::MaxFlowrate: return {{_L("Height of the first failing spot:"), _L("mm")}};
    case FilamentCalibStep::PressureAdvance: return {{_L("Pressure advance:"), wxString()}};
    case FilamentCalibStep::Retraction: return {{_L("Retraction length:"), _L("mm")}};
    case FilamentCalibStep::Cooling:
        return {{_L("Minimum fan speed:"), wxString("%")}, {_L("Maximum fan speed:"), wxString("%")}, {_L("Overhang fan speed:"), wxString("%")}};
    default: return {};
    }
}

// The printer's settings and the filament preset's, which is what suggested_params reads.
DynamicPrintConfig params_config(const Preset* filament)
{
    DynamicPrintConfig config = wxGetApp().preset_bundle->printers.get_edited_preset().config;
    if (filament != nullptr)
        config.apply(filament->config);
    return config;
}

// The current values of `keys` in `config`, serialized; a key the config lacks is left out.
std::map<std::string, std::string> snapshot_keys(const DynamicPrintConfig& config, const std::vector<std::string>& keys)
{
    std::map<std::string, std::string> values;
    for (const std::string& key : keys)
        if (config.has(key))
            values[key] = config.opt_serialize(key);
    return values;
}

// The text of a step's button in the list; a finished step gets a check mark.
wxString step_button_label(size_t index, bool done)
{
    return wxString::Format("%s%d. %s", done ? wxString(wxT("\u2713 ")) : wxString(), int(index + 1), step_title(k_steps[index]));
}

// `value` for every element of the option `key` of `config`, serialized; a scalar option takes it as it is.
std::string serialize_for_all(const DynamicPrintConfig& config, const std::string& key, const std::string& value)
{
    const auto* vec = dynamic_cast<const ConfigOptionVectorBase*>(config.option(key));
    std::string out = value;
    for (size_t i = 1; vec != nullptr && i < vec->size(); ++i)
        out += "," + value;
    return out;
}

// Sets a flag for the scope; the tab change handlers that Apply and Restore trigger can open modal prompts that let a second click in.
struct ScopedFlag
{
    explicit ScopedFlag(bool& flag) : m_flag(flag) { m_flag = true; }
    ~ScopedFlag() { m_flag = false; }
    bool& m_flag;
};

} // namespace

void FilamentCalibrationWizard::show(wxWindow* parent)
{
    if (!s_wizard)
        s_wizard = new FilamentCalibrationWizard(parent);
    if (s_wizard->IsShown())
        s_wizard->refresh_all();
    s_wizard->Show();
    s_wizard->Raise();
}

FilamentCalibrationWizard::FilamentCalibrationWizard(wxWindow* parent)
    : DPIDialog(parent ? parent : static_cast<wxWindow*>(wxGetApp().mainframe), wxID_ANY, _L("Filament calibration wizard"), wxDefaultPosition,
                wxDefaultSize, wxCAPTION | wxCLOSE_BOX)
{
    SetBackgroundColour(*wxWHITE);
    SetFont(Label::Body_14);

    auto* sizer = new wxBoxSizer(wxVERTICAL);

    m_filament = std::make_unique<CalibFilamentSelector>(this);
    m_filament->set_on_change([this] { refresh_filament(); });
    sizer->Add(m_filament->sizer(), 0, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, FromDIP(10));
    m_filament_name = new Label(this);
    sizer->Add(m_filament_name, 0, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, FromDIP(10));

    auto* step_list = new wxBoxSizer(wxVERTICAL);
    m_book          = new wxSimplebook(this);
    for (size_t i = 0; i < std::size(k_steps); ++i) {
        auto* button = new Button(this, step_button_label(i, false));
        button->Bind(wxEVT_BUTTON, [this, i](wxCommandEvent&) { select_step(i); });
        step_list->Add(button, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
        m_step_buttons.push_back(button);
        m_book->AddPage(create_page(k_steps[i]), wxString());
    }

    auto* body = new wxBoxSizer(wxHORIZONTAL);
    body->Add(step_list, 0, wxEXPAND | wxRIGHT, FromDIP(15));
    body->Add(m_book, 1, wxEXPAND);
    sizer->Add(body, 1, wxEXPAND | wxALL, FromDIP(10));

    m_buttons = new DialogButtons(this, {"Return", "Next", "Close"});
    m_buttons->GetRETURN()->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { select_step(m_current - 1); });
    m_buttons->GetNEXT()->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { select_step(m_current + 1); });
    m_buttons->GetLAST()->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Close(); });
    m_restore_button = new Button(this, _L("Restore test settings"));
    m_restore_button->SetToolTip(_L("Return the print, printer and filament settings that the tests changed to what they were before the first test."));
    m_restore_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { restore_test_settings(); });
    m_page_buttons.push_back(m_restore_button);
    sizer->Add(m_restore_button, 0, wxLEFT | wxBOTTOM, FromDIP(10));
    sizer->Add(m_buttons, 0, wxEXPAND);

    m_filament_name->SetLabel(wxString());
    refresh_filament();
    select_step(0);
    SetSizerAndFit(sizer);
    CenterOnParent();
    wxGetApp().UpdateDlgDarkUI(this);

    // Presets can change in the main window while this one stays open.
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& event) {
        if (event.GetActive())
            refresh_all();
        event.Skip();
    });
}

wxPanel* FilamentCalibrationWizard::create_page(FilamentCalibStep step)
{
    auto* page = new wxPanel(m_book);
    page->SetBackgroundColour(*wxWHITE);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* title = new Label(page, Label::Head_16, step_title(step));
    sizer->Add(title, 0, wxBOTTOM, FromDIP(8));
    // The pressure advance page swaps its test for a pointer to Flow dynamics calibration on Bambu printers.
    // Each group sits in its own panel, so showing one hides the other without touching the visibility of its labels.
    const bool is_pa    = step == FilamentCalibStep::PressureAdvance;
    auto*      content  = is_pa ? new wxBoxSizer(wxVERTICAL) : sizer;
    wxWindow*  host     = page;
    wxPanel*   normal   = nullptr;
    if (is_pa) {
        normal = new wxPanel(page);
        normal->SetBackgroundColour(*wxWHITE);
        normal->SetSizer(content);
        host = normal;
    }
    for (const wxString& text : step_text(step)) {
        auto* label = new Label(host, text);
        label->Wrap(FromDIP(440));
        m_texts.push_back(label);
        content->Add(label, 0, wxBOTTOM, FromDIP(8));
    }

    auto add_input = [&](wxFlexGridSizer* grid, const wxString& label, const wxString& unit) {
        auto* input = new TextInput(host, wxString(), unit, "", wxDefaultPosition, FromDIP(wxSize(120, -1)));
        input->GetTextCtrl()->SetValidator(wxTextValidator(wxFILTER_NUMERIC));
        grid->Add(new Label(host, label), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(input, 0, wxALIGN_CENTER_VERTICAL);
        m_inputs.push_back(input);
        return input;
    };
    auto new_grid = [&] { return new wxFlexGridSizer(2, FromDIP(4), FromDIP(10)); };

    const bool has_test = step != FilamentCalibStep::Cooling && step != FilamentCalibStep::SpeedProfile && step != FilamentCalibStep::CheckPrint;
    if (step != FilamentCalibStep::FlowRatio && has_test) {
        auto* grid = new_grid();
        auto* start = add_input(grid, _L("Start:"), range_unit(step));
        auto* end   = add_input(grid, _L("End:"), range_unit(step));
        TextInput* step_input = nullptr;
        if (step == FilamentCalibStep::Temperature) {
            // The tower prints fixed blocks, so the step is shown, not edited.
            grid->Add(new Label(host, _L("Step:")), 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(new Label(host, wxString::Format("%d %s", int(kCalibTempBlock), range_unit(step))), 0,
                      wxALIGN_CENTER_VERTICAL);
        } else
            step_input = add_input(grid, _L("Step:"), range_unit(step));
        m_ranges[step] = {start, end, step_input};
        content->Add(grid, 0, wxBOTTOM, FromDIP(8));
    }
    if (has_test) {
        auto* start = new Button(host, _L("Start test"));
        start->Bind(wxEVT_BUTTON, [this, step](wxCommandEvent&) { start_test(step); });
        m_page_buttons.push_back(start);
        m_start_buttons[step] = start;
        content->Add(start, 0, wxBOTTOM, FromDIP(8));

        auto* ready = new Label(host, _L("The test is ready on the Prepare tab. Slice and print it, then read the result off the print as described above."));
        ready->Wrap(FromDIP(440));
        ready->Hide();
        m_texts.push_back(ready);
        m_ready[step] = ready;
        content->Add(ready, 0, wxBOTTOM, FromDIP(12));
    }

    auto* result_label = new Label(host, wxString());
    const auto inputs = result_inputs(step);
    if (step == FilamentCalibStep::FlowRatio) {
        auto* grid  = new_grid();
        auto* combo = new ::ComboBox(host, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(120, -1)), 0, nullptr, wxCB_READONLY);
        for (int i = -5; i <= 5; ++i)
            combo->Append(wxString::Format("%+.2f", i / 100.));
        combo->SetSelection(5);
        m_flow_combo = combo;
        grid->Add(new Label(host, _L("Label of the best block:")), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(combo, 0, wxALIGN_CENTER_VERTICAL);
        content->Add(grid, 0, wxBOTTOM, FromDIP(8));
    } else if (!inputs.empty()) {
        auto* grid = new_grid();
        for (const ResultInput& input : inputs)
            m_result_inputs[step].push_back(add_input(grid, input.label, input.unit));
        content->Add(grid, 0, wxBOTTOM, FromDIP(8));
    }
    if (has_test || step == FilamentCalibStep::Cooling) {
        auto* apply = new Button(host, _L("Apply to preset"));
        apply->Bind(wxEVT_BUTTON, [this, step](wxCommandEvent&) { apply_result(step); });
        m_page_buttons.push_back(apply);
        content->Add(apply, 0, wxBOTTOM, FromDIP(8));

        result_label->Wrap(FromDIP(440));
        m_texts.push_back(result_label);
        result_label->Hide();
        m_results[step] = result_label;
        content->Add(result_label, 0, wxBOTTOM, FromDIP(8));

        auto* save = new Button(host, _L("Save preset"));
        save->Enable(false);
        save->Bind(wxEVT_BUTTON, [this, step](wxCommandEvent&) {
            if (m_busy)
                return;
            const ScopedFlag busy(m_busy);
            // Save the slot Apply wrote to, not the one the selector shows now.
            const auto applied = m_applied.find(step);
            Tab*       tab     = wxGetApp().get_tab(Preset::TYPE_FILAMENT);
            if (applied != m_applied.end() && (has_filament_originals(applied->second.preset) || other_test_in_filament_tab(applied->second.preset))) {
                warn_other_test_set_up();
                return;
            }
            if (applied == m_applied.end() || tab == nullptr)
                return;
            if (!wxGetApp().sidebar().load_filament_in_tab(size_t(applied->second.slot)) ||
                wxGetApp().preset_bundle->filaments.get_edited_preset().name != applied->second.preset) {
                MessageDialog dlg(this, _L("The filament preset could not be opened for editing."), wxEmptyString, wxICON_WARNING | wxOK);
                dlg.ShowModal();
                return;
            }
            tab->save_preset();
        });
        m_page_buttons.push_back(save);
        m_save_buttons[step] = save;
        content->Add(save, 0);
    } else {
        result_label->Destroy();
        if (step == FilamentCalibStep::SpeedProfile) {
            auto* open = new Button(host, _L("Open the Process tab"));
            open->Bind(wxEVT_BUTTON, [](wxCommandEvent&) { wxGetApp().mainframe->select_tab(TAB_ID_PREPARE); });
            m_page_buttons.push_back(open);
            content->Add(open, 0);
        }
    }

    if (is_pa) {
        auto* bbl_panel = new wxPanel(page);
        bbl_panel->SetBackgroundColour(*wxWHITE);
        auto* bbl       = new wxBoxSizer(wxVERTICAL);
        bbl_panel->SetSizer(bbl);
        auto* explain = new Label(bbl_panel, _L("Bambu printers store the pressure advance per filament slot on the printer. Run Flow dynamics calibration "
                                           "from the Calibration tab, in the Print dialog or on the Device tab instead of this test."));
        explain->Wrap(FromDIP(440));
        m_texts.push_back(explain);
        bbl->Add(explain, 0, wxBOTTOM, FromDIP(8));
        auto* open = new Button(bbl_panel, _L("Open the Calibration tab"));
        open->Bind(wxEVT_BUTTON, [](wxCommandEvent&) { wxGetApp().mainframe->select_tab(TAB_ID_CALIBRATION); });
        m_page_buttons.push_back(open);
        bbl->Add(open, 0);
        sizer->Add(normal, 0);
        sizer->Add(bbl_panel, 0);
        m_pa_page   = page;
        m_pa_normal = normal;
        m_pa_bbl    = bbl_panel;
    }

    page->SetSizer(sizer);
    return page;
}

void FilamentCalibrationWizard::select_step(size_t index)
{
    m_current = std::min(index, std::size(k_steps) - 1);
    m_book->ChangeSelection(m_current);
    for (size_t i = 0; i < m_step_buttons.size(); ++i)
        m_step_buttons[i]->SetStyle(i == m_current ? ButtonStyle::Confirm : ButtonStyle::Regular, ButtonType::Choice);
    m_buttons->GetRETURN()->Enable(m_current > 0);
    m_buttons->GetNEXT()->Enable(m_current + 1 < std::size(k_steps));
    m_book->GetPage(m_current)->Layout(); // only the current page is laid out; labels hidden elsewhere leave a gap
}

// Shows the calibrated filament preset and fills the test ranges with the values suggested for it.
void FilamentCalibrationWizard::refresh_filament()
{
    const Preset* preset = m_filament->preset();
    m_filament_name->SetLabel(
        // TRN %1% is the name of a filament preset.
        format_wxstr(_L("Calibrating filament preset: %1%"), preset != nullptr ? from_u8(preset->label(false)) : wxString()));

    for (auto& [step, button] : m_start_buttons)
        // The Flow dynamics page of a Bambu printer replaces the pressure advance test.
        button->Enable(preset != nullptr && !(step == FilamentCalibStep::PressureAdvance && wxGetApp().preset_bundle->is_bbl_vendor()));

    update_restore_button();

    if (m_pa_page != nullptr) {
        const bool bbl = wxGetApp().preset_bundle->is_bbl_vendor();
        m_pa_normal->Show(!bbl);
        m_pa_bbl->Show(bbl);
        relayout_page();
    }

    // A test started for another preset or slot is not the one that will print with this filament.
    const std::string printer_name = wxGetApp().preset_bundle->printers.get_edited_preset().name;
    bool              hid          = false;
    for (const auto& [step, run] : m_runs)
        if (m_ready.at(step)->IsShown() &&
            (preset == nullptr || run.filament_preset != preset->name || run.slot != m_filament->filament_id() || run.printer_preset != printer_name)) {
            m_ready.at(step)->Hide();
            hid = true;
        }
    if (hid) {
        relayout_page();
        GetSizer()->SetSizeHints(this);
    }

    // Typed values stay while a step's suggestion is unchanged.
    // FromDouble and ToDouble use the user's locale, like the calibration dialogs, so ToDouble reads the fields back.
    const DynamicPrintConfig config = params_config(preset);
    for (const auto& [step, fields] : m_ranges) {
        const Calib_Params params = suggested_params(step, config);
        const std::array<double, 3> suggestion{params.start, params.end, params.step};
        const auto it = m_filled.find(step);
        if (it != m_filled.end() && it->second == suggestion)
            continue;
        m_filled[step] = suggestion;
        fields[0]->GetTextCtrl()->SetValue(wxString::FromDouble(params.start));
        fields[1]->GetTextCtrl()->SetValue(wxString::FromDouble(params.end));
        if (fields[2] != nullptr)
            fields[2]->GetTextCtrl()->SetValue(wxString::FromDouble(params.step));
    }
}

// Starts Orca's test for the step with the range typed on its page and remembers what step 4 needs to restore and apply.
void FilamentCalibrationWizard::start_test(FilamentCalibStep step)
{
    if (m_busy)
        return;
    const ScopedFlag busy(m_busy);
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    const Preset* preset = m_filament->preset();
    if (preset == nullptr)
        return;

    Calib_Params params = suggested_params(step, params_config(preset));
    if (step == FilamentCalibStep::FlowRatio)
        params.mode = CalibMode::Calib_Flow_Rate; // YOLO takes no range
    else {
        const auto& fields = m_ranges.at(step);
        bool        ok     = fields[0]->GetTextCtrl()->GetValue().ToDouble(&params.start);
        ok                 = ok && fields[1]->GetTextCtrl()->GetValue().ToDouble(&params.end);
        if (fields[2] != nullptr)
            ok = ok && fields[2]->GetTextCtrl()->GetValue().ToDouble(&params.step);
        if (!ok || check_calib_params(params, bundle.printers.get_edited_preset().config) != CalibParamsError::None) {
            MessageDialog msg_dlg(this, _L("The range is not valid for this test. Check the start, end and step values."), wxEmptyString,
                                  wxICON_WARNING | wxOK);
            msg_dlg.ShowModal();
            return;
        }
    }
    m_filament->apply_to(params);

    // Ask about the unsaved project and modified presets first, every time; the test itself then starts without prompts.
    // Prompts::Skip leaves the edited presets as the prompt left them.
    Plater* plater = wxGetApp().plater();
    // Restored first so Orca's "presets are modified" prompt cannot save or rename an earlier test's values into the user's presets.
    std::map<Preset::Type, Tab*> tabs;
    if (!resolve_tabs(tabs) || !restore_originals(tabs, {}, nullptr))
        return;
    const bool was_ready = std::any_of(m_ready.begin(), m_ready.end(), [](const auto& r) { return r.second->IsShown(); });
    for (auto& [other, label] : m_ready)
        label->Hide();
    update_restore_button();
    if (plater->new_project(Ops::Prompts::Ask, false, wxString()) == wxID_CANCEL) {
        if (was_ready) {
            relayout_page();
            MessageDialog dlg(this, _L("The settings of the test on the plate were reset. Start that test again before printing it."),
                              wxEmptyString, wxICON_WARNING | wxOK);
            dlg.ShowModal();
        }
        return;
    }

    // After the prompt, so edits it discarded or saved are not recorded; the presets may have been reloaded, so fetch them again.
    preset = m_filament->preset();
    if (preset == nullptr)
        return;
    m_filament->apply_to(params); // the prompt may have changed the project's filaments
    const CalibSideEffectKeys keys = test_side_effect_keys(step);
    TestRun                   run;
    run.params          = params;
    run.slot            = params.filament_id;
    run.filament_preset = preset->name;
    run.printer_preset  = bundle.printers.get_edited_preset().name;

    std::map<std::tuple<Preset::Type, std::string, std::string>, std::string> before;
    const auto take = [&before](Preset::Type type, const Preset& source, const std::vector<std::string>& names) {
        for (const auto& [key, value] : snapshot_keys(source.config, names))
            before.emplace(std::make_tuple(type, source.name, key), value);
    };
    take(Preset::TYPE_PRINT, bundle.prints.get_edited_preset(), keys.print);
    take(Preset::TYPE_FILAMENT, *preset, keys.filament);
    take(Preset::TYPE_PRINTER, bundle.printers.get_edited_preset(), keys.printer);

    const Ops::Prompts prompts = Ops::Prompts::Skip;
    switch (step) {
    case FilamentCalibStep::Temperature: plater->calib_temp(params, prompts); break;
    case FilamentCalibStep::MaxFlowrate: plater->calib_max_vol_speed(params, prompts); break;
    case FilamentCalibStep::FlowRatio:
        plater->calib_flowrate(true, 1, ipArchimedeanChords, params.filament_id, params.extruder_id, prompts);
        break;
    case FilamentCalibStep::PressureAdvance: plater->calib_pa(params, prompts); break;
    case FilamentCalibStep::Retraction: plater->calib_retraction(params, prompts); break;
    default: return;
    }

    // A calib_* may write preset keys before an early return, so the snapshot is merged either way. A key already recorded
    // and not restored yet keeps its first value, the true original.
    m_originals.insert(before.begin(), before.end());
    update_restore_button();

    // The calib_* return nothing and leave early on a refusal, a missing asset or a filament they cannot select. The prompt
    // above emptied the project, so a model in it is the test.
    if (plater->model().objects.empty()) {
        m_runs.erase(step);
        relayout_page();
        GetSizer()->SetSizeHints(this);
        MessageDialog msg_dlg(this, _L("The test was not created, and the plate is now an empty new project."), wxEmptyString,
                              wxICON_WARNING | wxOK);
        msg_dlg.ShowModal();
        return;
    }
    m_runs[step] = std::move(run);
    m_ready.at(step)->Show();
    update_restore_button();
    relayout_page();
    GetSizer()->SetSizeHints(this);
}

// Restores what the tests changed in the edited presets, then writes the step's result into the filament preset of the
// selected slot. Saved presets are not touched; the user saves the edited filament preset with "Save preset".
void FilamentCalibrationWizard::apply_result(FilamentCalibStep step)
{
    if (m_busy)
        return;
    const ScopedFlag busy(m_busy);
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    const Preset* selected = m_filament->preset();
    if (selected == nullptr)
        return;
    // Copied: the dialogs below and the tabs' handlers may reload the presets, so the pointer is not used after the first one.
    const std::string         preset_name = selected->name;
    const DynamicPrintConfig  preset_config = selected->config;
    const auto warn = [this](const wxString& text) {
        MessageDialog dlg(this, text, wxEmptyString, wxICON_WARNING | wxOK);
        dlg.ShowModal();
    };

    std::vector<double> input;
    if (step == FilamentCalibStep::FlowRatio)
        input.push_back((m_flow_combo->GetSelection() - 5) / 100.);
    else
        for (TextInput* field : m_result_inputs[step]) {
            double value = 0.;
            if (!field->GetTextCtrl()->GetValue().ToDouble(&value)) {
                warn(_L("The value is not a number."));
                return;
            }
            input.push_back(value);
        }

    const auto run = m_runs.find(step);
    if (run == m_runs.end() && step != FilamentCalibStep::Cooling) {
        warn(_L("Start the test of this step from the wizard first, so the result can be checked against what it printed."));
        return;
    }
    const auto values = result_values(step, input, run != m_runs.end() ? run->second.params : Calib_Params(), preset_config);
    if (values.empty()) {
        warn(_L("The value is outside what the test printed, or it is not valid."));
        return;
    }

    if (run != m_runs.end() && (run->second.filament_preset != preset_name || run->second.printer_preset != bundle.printers.get_edited_preset().name)) {
        MessageDialog dlg(this, _L("The test was started for another filament or printer preset than the ones selected now. Apply the result to the "
                                   "selected filament preset anyway?"),
                          wxEmptyString, wxICON_QUESTION | wxYES_NO);
        if (dlg.ShowModal() != wxID_YES)
            return;
    }

    // Resolved before anything is written.
    std::map<Preset::Type, Tab*> tabs;
    if (!resolve_tabs(tabs))
        return;

    if (other_test_in_filament_tab(preset_name)) {
        warn_other_test_set_up();
        return;
    }

    // Edits go to the filament preset the wizard's slot shows.
    if (!wxGetApp().sidebar().load_filament_in_tab(size_t(m_filament->filament_id())) ||
        bundle.filaments.get_edited_preset().name != preset_name) {
        warn(_L("The filament preset could not be opened for editing."));
        return;
    }

    // Whatever other tests are still on the plate keep their changes; they are restored when that step is applied or by the button.
    std::set<std::pair<Preset::Type, std::string>> keep;
    for (const FilamentCalibStep other : k_steps)
        if (other != step && m_ready.count(other) && m_ready.at(other)->IsShown()) {
            const CalibSideEffectKeys side = test_side_effect_keys(other);
            for (const auto& [type, names] : {std::make_pair(Preset::TYPE_PRINT, &side.print), std::make_pair(Preset::TYPE_FILAMENT, &side.filament),
                                              std::make_pair(Preset::TYPE_PRINTER, &side.printer)})
                for (const std::string& key : *names)
                    keep.emplace(type, key);
        }
    if (!restore_originals(tabs, keep, &values))
        return;
    m_applied[step] = {m_filament->filament_id(), preset_name};
    // The result is in the edited preset now; a later restore must not undo it, and this step's test is no longer set up.
    for (const auto& [key, value] : values)
        m_originals.erase(std::make_tuple(Preset::TYPE_FILAMENT, preset_name, key));
    if (const auto ready = m_ready.find(step); ready != m_ready.end())
        ready->second->Hide();

    wxString written;
    for (const auto& [key, value] : values)
        written += (written.empty() ? wxString() : wxString("\n")) + format_wxstr(_L("Wrote %1% = %2%"), from_u8(key), from_u8(value));
    m_results.at(step)->SetLabel(written);
    m_results.at(step)->Wrap(FromDIP(440));
    m_results.at(step)->Show();
    update_restore_button();
    for (size_t i = 0; i < std::size(k_steps); ++i)
        if (k_steps[i] == step)
            m_step_buttons[i]->SetLabel(step_button_label(i, true));
    relayout_page();
    GetSizer()->SetSizeHints(this);
}

bool FilamentCalibrationWizard::resolve_tabs(std::map<Preset::Type, Tab*>& tabs)
{
    for (const Preset::Type type : {Preset::TYPE_PRINT, Preset::TYPE_PRINTER, Preset::TYPE_FILAMENT}) {
        Tab* tab = wxGetApp().get_tab(type);
        if (tab == nullptr) {
            MessageDialog dlg(this, _L("The settings tabs are not available."), wxEmptyString, wxICON_WARNING | wxOK);
            dlg.ShowModal();
            return false;
        }
        tabs[type] = tab;
    }
    return true;
}

// Writes the saved originals of the edited presets back through the tabs, then drops them. Keys in `keep` (type and key) stay
// recorded. `result` is written into the filament preset in the same transaction and wins over a restored key. The tabs' normal
// change handlers run, so Orca's own prompts (e.g. clumping detection) may appear.
bool FilamentCalibrationWizard::restore_originals(const std::map<Preset::Type, Tab*>& tabs, const std::set<std::pair<Preset::Type, std::string>>& keep,
                                                  const std::vector<std::pair<std::string, std::string>>* result)
{
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    const std::map<Preset::Type, std::string> edited{{Preset::TYPE_PRINT, bundle.prints.get_edited_preset().name},
                                                      {Preset::TYPE_PRINTER, bundle.printers.get_edited_preset().name},
                                                      {Preset::TYPE_FILAMENT, bundle.filaments.get_edited_preset().name}};
    try {
        for (const Preset::Type type : {Preset::TYPE_PRINT, Preset::TYPE_PRINTER, Preset::TYPE_FILAMENT}) {
            std::vector<std::pair<std::string, std::string>> batch;
            std::vector<std::tuple<Preset::Type, std::string, std::string>> keys;
            for (const auto& [id, value] : m_originals)
                if (std::get<0>(id) == type && std::get<1>(id) == edited.at(type) && !keep.count({type, std::get<2>(id)})) {
                    batch.emplace_back(std::get<2>(id), value);
                    keys.push_back(id);
                }
            if (type == Preset::TYPE_FILAMENT && result != nullptr)
                for (const auto& [key, value] : *result) {
                    batch.erase(std::remove_if(batch.begin(), batch.end(), [&key = key](const auto& kv) { return kv.first == key; }), batch.end());
                    batch.emplace_back(key, serialize_for_all(bundle.filaments.get_edited_preset().config, key, value));
                }
            if (batch.empty())
                continue;
            tabs.at(type)->apply_preset_config_values(batch);
            for (const auto& id : keys)
                m_originals.erase(id);
        }
    } catch (const std::exception& e) {
        MessageDialog dlg(this, format_wxstr(_L("Applying the values failed: %1%"), from_u8(e.what())), wxEmptyString, wxICON_WARNING | wxOK);
        dlg.ShowModal();
        return false;
    }
    return true;
}

// The test on the plate is no longer set up once its settings are restored.
void FilamentCalibrationWizard::restore_test_settings()
{
    if (m_busy)
        return;
    const ScopedFlag busy(m_busy);
    std::map<Preset::Type, Tab*> tabs;
    if (!resolve_tabs(tabs))
        return;
    // Only the edited filament preset is restored, without switching the tab. When the tab left another preset, its test values
    // were discarded, or saved or transferred by the unsaved-changes dialog. Entries whose saved value already equals the original
    // are done; the others stay and become restorable when that preset is edited again.
    if (!restore_originals(tabs, {}, nullptr))
        return;
    PresetBundle&     bundle = *wxGetApp().preset_bundle;
    const std::string edited = bundle.filaments.get_edited_preset().name;
    for (auto it = m_originals.begin(); it != m_originals.end();) {
        const auto& [type, name, key] = it->first;
        const Preset* saved = type == Preset::TYPE_FILAMENT && name != edited ? bundle.filaments.find_preset(name, false) : nullptr;
        const bool    done  = saved != nullptr && (!saved->config.has(key) || saved->config.opt_serialize(key) == it->second);
        it = type == Preset::TYPE_FILAMENT && name != edited && (saved == nullptr || done) ? m_originals.erase(it) : std::next(it);
    }
    for (auto& [step, label] : m_ready)
        label->Hide();
    update_restore_button();
    relayout_page();
    GetSizer()->SetSizeHints(this);
}

bool FilamentCalibrationWizard::has_filament_originals(const std::string& preset) const
{
    return std::any_of(m_originals.begin(), m_originals.end(),
                       [&preset](const auto& original) { return std::get<0>(original.first) == Preset::TYPE_FILAMENT && std::get<1>(original.first) == preset; });
}

// The filament tab holds another preset that still has another test's values; switching would offer to save or transfer them.
bool FilamentCalibrationWizard::other_test_in_filament_tab(const std::string& target) const
{
    const std::string& edited = wxGetApp().preset_bundle->filaments.get_edited_preset().name;
    return edited != target && has_filament_originals(edited);
}

void FilamentCalibrationWizard::warn_other_test_set_up()
{
    MessageDialog dlg(this, _L("Another test is still set up on the plate with changes to this filament preset. Finish that test or use "
                               "Restore test settings first, so the preset is saved without them."),
                      wxEmptyString, wxICON_WARNING | wxOK);
    dlg.ShowModal();
}

// Shows or hides the labels of the pressure advance panels and lays the page out again.
void FilamentCalibrationWizard::relayout_page()
{
    for (wxPanel* panel : {m_pa_normal, m_pa_bbl})
        if (panel != nullptr) {
            panel->InvalidateBestSize();
            panel->Layout();
        }
    m_book->GetPage(m_current)->Layout();
}

void FilamentCalibrationWizard::update_restore_button()
{
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    const std::string& print   = bundle.prints.get_edited_preset().name;
    const std::string& printer = bundle.printers.get_edited_preset().name;
    const std::string& filament = bundle.filaments.get_edited_preset().name;
    const auto&        slots   = bundle.filament_presets;
    const bool any = std::any_of(m_originals.begin(), m_originals.end(), [&](const auto& original) {
        const Preset::Type type = std::get<0>(original.first);
        const std::string& name = std::get<1>(original.first);
        return name == (type == Preset::TYPE_PRINT ? print : type == Preset::TYPE_PRINTER ? printer : filament);
    });
    m_restore_button->Enable(any);

    // Save works only while the slot Apply wrote to still holds the preset it wrote to, and no test still set up has
    // changed that preset's filament keys.
    for (auto& [step, button] : m_save_buttons) {
        const auto applied = m_applied.find(step);
        button->Enable(applied != m_applied.end() && size_t(applied->second.slot) < slots.size() && slots[applied->second.slot] == applied->second.preset &&
                       !has_filament_originals(applied->second.preset));
    }
}

void FilamentCalibrationWizard::sys_color_changed()
{
    if (s_wizard)
        s_wizard->on_sys_color_changed();
}

void FilamentCalibrationWizard::on_sys_color_changed()
{
    // Back to the light colours the windows were created with; UpdateDlgDarkUI maps them for the current theme.
    SetBackgroundColour(*wxWHITE);
    for (size_t i = 0; i < m_book->GetPageCount(); ++i)
        m_book->GetPage(i)->SetBackgroundColour(*wxWHITE);
    for (wxPanel* panel : {m_pa_normal, m_pa_bbl})
        if (panel != nullptr)
            panel->SetBackgroundColour(*wxWHITE);
    wxGetApp().UpdateDlgDarkUI(this);
    // The drop-down arrows are theme-dependent bitmaps drawn from the combos' own state.
    m_filament->combo()->Rescale();
    if (m_flow_combo)
        m_flow_combo->Rescale();
    Refresh();
}

void FilamentCalibrationWizard::refresh_all()
{
    m_filament->refresh();
    refresh_filament();
    GetSizer()->SetSizeHints(this);
}

void FilamentCalibrationWizard::on_dpi_changed(const wxRect&)
{
    for (Button* button : m_step_buttons)
        button->Rescale();
    for (Button* button : m_page_buttons)
        button->Rescale();
    for (int i = 0; i < 3; ++i)
        m_buttons->GetButtonFromIndex(i)->Rescale();
    m_filament->combo()->SetMinSize(FromDIP(wxSize(260, -1)));
    m_filament->combo()->Rescale();
    m_flow_combo->SetMinSize(FromDIP(wxSize(120, -1)));
    m_flow_combo->Rescale();
    for (TextInput* input : m_inputs) {
        input->SetMinSize(wxSize(FromDIP(120), 0)); // y 0 stays, so the height can shrink
        input->SetSize(FromDIP(wxSize(120, 0))); // messureSize() only raises the height, so drop the old one first
        input->Rescale();
    }
    for (Label* text : m_texts)
        text->Wrap(FromDIP(440));
    GetSizer()->SetSizeHints(this);
    Refresh();
}

}} // namespace Slic3r::GUI
