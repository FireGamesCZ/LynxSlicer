#include "GCodeSubstitutionsDialog.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <wx/colour.h>
#include <wx/defs.h>
#include <wx/event.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/string.h>
#include <wx/textctrl.h>
#include <wx/window.h>

#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MsgDialog.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/DialogButtons.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/LabeledCheckBox.hpp"
#include "Widgets/TextInput.hpp"
#include "libslic3r/Exception.hpp"
#include "libslic3r/GCode/FindReplace.hpp"

namespace Slic3r::GUI {

// Positions of the values of a rule in the setting.
enum { FIND, REPLACE, FLAGS, NOTE, RULE_SIZE };

class GCodeSubstitutionsDialog::Row : public wxPanel
{
public:
    Row(wxWindow* parent, const std::vector<std::string>& rule) : wxPanel(parent), m_rule(rule)
    {
        SetBackgroundColour(*wxWHITE);

        m_number = new Label(this, Label::Body_13);
        m_number->SetMinSize(wxSize(FromDIP(24), -1));

        auto* texts = new wxBoxSizer(wxHORIZONTAL);
        auto add_text = [this, texts](int index, const wxString& name, int proportion) {
            auto* input = new ::TextInput(this, from_u8(m_rule[index]), "", "", wxDefaultPosition, FromDIP(wxSize(120, 26)));
            input->SetName(name);
            texts->Add(input, proportion, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
            m_texts[index]    = input;
            m_original[index] = input->GetTextCtrl()->GetValue();
        };
        add_text(FIND, _L("Find"), 3);
        add_text(REPLACE, _L("Replace with"), 3);
        add_text(NOTE, _L("Note"), 2);

        m_delete = new Button(this, "", "delete", 0, 16);
        m_delete->SetStyle(ButtonStyle::Regular, ButtonType::Icon);
        m_delete->SetToolTip(_L("Delete this rule"));
        m_delete->SetName(_L("Delete this rule"));

        auto* switches = new wxBoxSizer(wxHORIZONTAL);
        for (size_t i = 0; i < m_switches.size(); ++i) {
            // In the order of FLAG_LETTERS.
            const wxString label = i == 0 ? _L("Regular expression") : i == 1 ? _L("Case insensitive") :
                                   i == 2 ? _L("Whole word") : _L("Dot matches line breaks");
            m_switches[i] = new LabeledCheckBox(this, label);
            m_switches[i]->SetValue(has_flag(i));
            switches->Add(m_switches[i], 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(16));
        }
        m_switches[3]->SetToolTip(_L("For a regular expression: a dot also matches a line break, and ^ and $ match only at the start and the end of the layer."));
        m_switches[3]->Enable(has_flag(0));
        m_switches[0]->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& event) {
            m_switches[3]->Enable(m_switches[0]->GetValue());
            event.Skip();
        });

        auto* fields = new wxBoxSizer(wxVERTICAL);
        fields->Add(texts, 0, wxEXPAND);
        fields->Add(switches, 0, wxTOP, FromDIP(6));

        auto* sizer = new wxBoxSizer(wxHORIZONTAL);
        sizer->Add(m_number, 0, wxTOP, FromDIP(4));
        sizer->Add(fields, 1, wxEXPAND);
        // The margin keeps an overlay scrollbar off the button.
        sizer->Add(m_delete, 0, wxALIGN_TOP | wxRIGHT, FromDIP(14));
        SetSizer(sizer);
    }

    // The values of the rule. What was not edited is returned as it was given, as a text box may not keep all of it.
    std::vector<std::string> rule() const
    {
        std::vector<std::string> out = m_rule;
        for (int index : {FIND, REPLACE, NOTE})
            if (const wxString text = m_texts[index]->GetTextCtrl()->GetValue(); text != m_original[index])
                out[index] = into_u8(text);
        bool        changed = false;
        std::string flags;
        for (size_t i = 0; i < m_switches.size(); ++i) {
            changed |= m_switches[i]->GetValue() != has_flag(i);
            if (m_switches[i]->GetValue())
                flags += FLAG_LETTERS[i];
        }
        if (changed)
            out[FLAGS] = flags;
        return out;
    }

    void set_number(size_t number) { m_number->SetLabel(wxString::Format("%d", int(number))); }
    Button* delete_button() { return m_delete; }
    void focus() { m_texts[FIND]->GetTextCtrl()->SetFocus(); }

    void rescale()
    {
        m_number->SetMinSize(wxSize(FromDIP(24), -1));
        for (int index : {FIND, REPLACE, NOTE})
            m_texts[index]->Rescale();
        for (LabeledCheckBox* box : m_switches)
            box->Rescale();
        m_delete->Rescale();
    }

private:
    static constexpr const char* FLAG_LETTERS = "riws";

    bool has_flag(size_t i) const
    {
        const char lower = FLAG_LETTERS[i];
        return m_rule[FLAGS].find(lower) != std::string::npos || m_rule[FLAGS].find(char(lower - 'a' + 'A')) != std::string::npos;
    }

    std::vector<std::string>            m_rule;
    Label*                              m_number{nullptr};
    std::array<::TextInput*, RULE_SIZE> m_texts{};
    std::array<wxString, RULE_SIZE>     m_original;
    std::array<LabeledCheckBox*, 4>     m_switches{};
    Button*                             m_delete{nullptr};
};

GCodeSubstitutionsDialog::GCodeSubstitutionsDialog(wxWindow* parent, const std::vector<std::string>& values)
    : DPIDialog(parent, wxID_ANY, _L("G-code Substitutions"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    , m_values(values)
{
    SetBackgroundColour(*wxWHITE);
    SetFont(Label::Body_14);

    auto* help = new Label(this, Label::Body_13,
        _L("The rules are applied in this order to each layer and to the start and end G-code. "
           "Without a regular expression, \\n stands for a line break."), LB_AUTO_WRAP, wxSize(FromDIP(840), -1));

    // Headings, in the widths of the texts of a row.
    auto* headings = new wxBoxSizer(wxHORIZONTAL);
    headings->AddSpacer(FromDIP(24));
    headings->Add(new Label(this, Label::Body_13, _L("Find")), 3, wxRIGHT, FromDIP(8));
    headings->Add(new Label(this, Label::Body_13, _L("Replace with")), 3, wxRIGHT, FromDIP(8));
    headings->Add(new Label(this, Label::Body_13, _L("Note")), 2, wxRIGHT, FromDIP(8));
    headings->AddSpacer(FromDIP(46));

    m_list = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_NONE);
    m_list->SetBackgroundColour(*wxWHITE);
    m_list->SetMinSize(FromDIP(wxSize(720, 300)));
    m_list->SetScrollRate(0, FromDIP(10));
    m_list_sizer = new wxBoxSizer(wxVERTICAL);
    m_list->SetSizer(m_list_sizer);

    m_add_button = new Button(this, _L("Add"));
    m_add_button->SetStyle(ButtonStyle::Regular, ButtonType::Window);
    m_add_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        Row* row = add_row(std::vector<std::string>(RULE_SIZE));
        update_rows();
        m_list->Scroll(-1, m_list->GetScrollRange(wxVERTICAL));
        row->focus();
    });
    m_delete_all_button = new Button(this, _L("Delete all"));
    m_delete_all_button->SetStyle(ButtonStyle::Regular, ButtonType::Window);
    m_delete_all_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { delete_all(); });
    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    actions->Add(m_add_button, 0, wxRIGHT, FromDIP(8));
    actions->Add(m_delete_all_button);

    auto* buttons = new DialogButtons(this, {"OK", "Cancel"});
    buttons->GetOK()->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { accept(); });
    buttons->GetCANCEL()->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_CANCEL); });

    auto* sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(help, 0, wxEXPAND | wxALL, FromDIP(12));
    sizer->Add(headings, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
    sizer->Add(m_list, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(12));
    sizer->Add(actions, 0, wxALL, FromDIP(12));
    sizer->Add(buttons, 0, wxEXPAND);

    // An incomplete rule at the end, which slicing refuses, is dropped.
    for (size_t i = 0; i + RULE_SIZE <= values.size(); i += RULE_SIZE)
        add_row({values.begin() + i, values.begin() + i + RULE_SIZE});
    if (m_rows.empty())
        add_row(std::vector<std::string>(RULE_SIZE));

    SetSizerAndFit(sizer);
    update_rows();
    CenterOnParent();
    wxGetApp().UpdateDlgDarkUI(this);
}

GCodeSubstitutionsDialog::Row* GCodeSubstitutionsDialog::add_row(const std::vector<std::string>& rule)
{
    auto* row = new Row(m_list, rule);
    // Destroying the row waits until the button has finished handling its click.
    row->delete_button()->Bind(wxEVT_BUTTON, [this, row](wxCommandEvent&) { CallAfter([this, row] { delete_row(row); }); });
    m_list_sizer->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(14));
    m_rows.push_back(row);
    if (IsShown())
        wxGetApp().UpdateDarkUIWin(row);
    return row;
}

void GCodeSubstitutionsDialog::delete_row(Row* row)
{
    // A second click may have queued the same row again.
    const auto it = std::find(m_rows.begin(), m_rows.end(), row);
    if (it == m_rows.end())
        return;
    m_rows.erase(it);
    row->Destroy();
    update_rows();
}

void GCodeSubstitutionsDialog::delete_all()
{
    if (MessageDialog(this, _L("Are you sure you want to delete all substitutions?"), _L("G-code Substitutions"),
                      wxYES_NO | wxICON_QUESTION).ShowModal() != wxID_YES)
        return;
    m_rows.clear();
    m_list_sizer->Clear(true);
    update_rows();
}

void GCodeSubstitutionsDialog::update_rows()
{
    for (size_t i = 0; i < m_rows.size(); ++i)
        m_rows[i]->set_number(i + 1);
    m_delete_all_button->Enable(!m_rows.empty());
    m_list->Layout();
    m_list->FitInside();
    m_list->Refresh();
}

void GCodeSubstitutionsDialog::accept()
{
    std::vector<std::string> all, used;
    for (const Row* row : m_rows) {
        const std::vector<std::string> rule = row->rule();
        std::copy(rule.begin(), rule.end(), std::back_inserter(all));
        // A row left empty is no rule.
        if (!rule[FIND].empty() || !rule[REPLACE].empty() || !rule[NOTE].empty())
            std::copy(rule.begin(), rule.end(), std::back_inserter(used));
    }
    try {
        GCodeFindReplace check(all);
    } catch (const Slic3r::RuntimeError& ex) {
        ErrorDialog(this, from_u8(ex.what()), false).ShowModal();
        return;
    }
    m_values = std::move(used);
    EndModal(wxID_OK);
}

void GCodeSubstitutionsDialog::on_dpi_changed(const wxRect&)
{
    for (Row* row : m_rows)
        row->rescale();
    m_add_button->Rescale();
    m_delete_all_button->Rescale();
    m_list->SetMinSize(FromDIP(wxSize(720, 300)));
    m_list->SetScrollRate(0, FromDIP(10));
    GetSizer()->SetSizeHints(this);
    update_rows();
    Refresh();
}

} // namespace Slic3r::GUI
