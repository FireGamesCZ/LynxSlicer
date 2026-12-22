#pragma once

#include <string>
#include <vector>

#include <wx/gdicmn.h>

#include "GUI_Utils.hpp"

class Button;
class wxBoxSizer;
class wxScrolledWindow;
class wxWindow;

namespace Slic3r::GUI {

// Edits the rules of the "gcode_substitutions" setting: a row per rule with the text to find, its replacement, a note
// and the four switches. See GCodeFindReplace for the format of the values.
class GCodeSubstitutionsDialog : public DPIDialog
{
public:
    GCodeSubstitutionsDialog(wxWindow* parent, const std::vector<std::string>& values);

    // The edited rules, valid after the dialog ended with wxID_OK.
    const std::vector<std::string>& values() const { return m_values; }

protected:
    void on_dpi_changed(const wxRect& suggested_rect) override;

private:
    class Row;

    Row* add_row(const std::vector<std::string>& rule);
    // Destroys the row; not to be called from an event of the row itself.
    void delete_row(Row* row);
    void delete_all();
    // Renumbers the rows and lays them out after their count changed.
    void update_rows();
    void accept();

    wxScrolledWindow*        m_list{nullptr};
    wxBoxSizer*              m_list_sizer{nullptr};
    Button*                  m_add_button{nullptr};
    Button*                  m_delete_all_button{nullptr};
    std::vector<Row*>        m_rows;
    std::vector<std::string> m_values;
};

} // namespace Slic3r::GUI
