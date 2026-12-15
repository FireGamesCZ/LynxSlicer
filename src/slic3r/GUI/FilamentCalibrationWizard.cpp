#include "FilamentCalibrationWizard.hpp"

#include <algorithm>
#include <iterator>
#include <map>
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
#include "format.hpp"
#include "Operations/Outcome.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/calib.hpp"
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
        auto* button = new Button(this, wxString::Format("%d. %s", int(i + 1), step_title(k_steps[i])));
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
    for (const wxString& text : step_text(step)) {
        auto* label = new Label(page, text);
        label->Wrap(FromDIP(440));
        m_texts.push_back(label);
        sizer->Add(label, 0, wxBOTTOM, FromDIP(8));
    }

    auto add_input = [&](wxFlexGridSizer* grid, const wxString& label, const wxString& unit) {
        auto* input = new TextInput(page, wxString(), unit, "", wxDefaultPosition, FromDIP(wxSize(120, -1)));
        input->GetTextCtrl()->SetValidator(wxTextValidator(wxFILTER_NUMERIC));
        grid->Add(new Label(page, label), 0, wxALIGN_CENTER_VERTICAL);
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
            grid->Add(new Label(page, _L("Step:")), 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(new Label(page, wxString::Format("%d %s", int(kCalibTempBlock), range_unit(step))), 0,
                      wxALIGN_CENTER_VERTICAL);
        } else
            step_input = add_input(grid, _L("Step:"), range_unit(step));
        m_ranges[step] = {start, end, step_input};
        sizer->Add(grid, 0, wxBOTTOM, FromDIP(8));
    }
    if (has_test) {
        auto* start = new Button(page, _L("Start test"));
        start->Bind(wxEVT_BUTTON, [this, step](wxCommandEvent&) { start_test(step); });
        m_page_buttons.push_back(start);
        m_start_buttons[step] = start;
        sizer->Add(start, 0, wxBOTTOM, FromDIP(8));

        auto* ready = new Label(page, _L("The test is ready on the Prepare tab. Slice and print it, then read the result off the print as described above."));
        ready->Wrap(FromDIP(440));
        ready->Hide();
        m_texts.push_back(ready);
        m_ready[step] = ready;
        sizer->Add(ready, 0, wxBOTTOM, FromDIP(12));
    }

    const auto inputs = result_inputs(step);
    if (step == FilamentCalibStep::FlowRatio) {
        auto* grid  = new_grid();
        auto* combo = new ::ComboBox(page, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(120, -1)), 0, nullptr, wxCB_READONLY);
        for (int i = -5; i <= 5; ++i)
            combo->Append(wxString::Format("%+.2f", i / 100.));
        combo->SetSelection(5);
        m_flow_combo = combo;
        grid->Add(new Label(page, _L("Label of the best block:")), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(combo, 0, wxALIGN_CENTER_VERTICAL);
        sizer->Add(grid, 0, wxBOTTOM, FromDIP(8));
    } else if (!inputs.empty()) {
        auto* grid = new_grid();
        for (const ResultInput& input : inputs)
            add_input(grid, input.label, input.unit);
        sizer->Add(grid, 0, wxBOTTOM, FromDIP(8));
    }
    if (has_test || step == FilamentCalibStep::Cooling) {
        auto* apply = new Button(page, _L("Apply to preset"));
        apply->Enable(false);
        m_page_buttons.push_back(apply);
        sizer->Add(apply, 0);
    } else if (step == FilamentCalibStep::SpeedProfile) {
        auto* open = new Button(page, _L("Open the Process tab"));
        open->Enable(false);
        m_page_buttons.push_back(open);
        sizer->Add(open, 0);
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
        m_book->GetPage(m_current)->Layout();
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
    if (plater->new_project(Ops::Prompts::Ask, false, wxString()) == wxID_CANCEL)
        return;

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

    // The new project replaced every earlier test model; their runs stay for step 4.
    for (auto& [other, label] : m_ready)
        label->Hide();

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

    // The calib_* return nothing and leave early on a refusal, a missing asset or a filament they cannot select. The prompt
    // above emptied the project, so a model in it is the test.
    if (plater->model().objects.empty()) {
        m_runs.erase(step);
        m_book->GetPage(m_current)->Layout();
        GetSizer()->SetSizeHints(this);
        MessageDialog msg_dlg(this, _L("The test was not created, and the plate is now an empty new project."), wxEmptyString,
                              wxICON_WARNING | wxOK);
        msg_dlg.ShowModal();
        return;
    }
    m_runs[step] = std::move(run);
    m_ready.at(step)->Show();
    m_book->GetPage(m_current)->Layout();
    GetSizer()->SetSizeHints(this);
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
