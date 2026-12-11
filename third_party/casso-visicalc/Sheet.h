#pragma once
#include <vector>
#include <string>
#include <string_view>
class VisiCalcSheet
{
public:
    struct Cell
    {
        size_t       column = 0;
        size_t       row    = 0;
        char         format = 0;        // the letter after /F, 0 for none
        bool         label  = false;
        bool         repeat = false;
        std::string  contents;          // a label's text, or the formula as typed
    };

    struct Value
    {
        enum class Kind { Blank, Label, Number, Boolean, NotAvailable, Error };

        Kind    kind   = Kind::Blank;
        double  number = 0;             // 1 or 0 for a truth value

        bool operator==(const Value& v) const { return kind==v.kind && number==v.number; }
    };

    struct Sheet
    {
        std::vector<Cell>  cells;
        size_t             columnWidth = 9;
        char               format      = 'G';
        bool               byColumns   = true;
        size_t             columns     = 0;
        size_t             rows        = 0;
    };

    static constexpr size_t kMaxColumns=63,kMaxRows=254;
    static bool ParseCoordinate(std::string_view,size_t&,size_t&,size_t&);
};
inline bool VisiCalcSheet::ParseCoordinate (std::string_view text, size_t & outColumn, size_t & outRow, size_t & outLength)
{
    size_t  at      = 0;
    size_t  column  = 0;
    size_t  letters = 0;
    size_t  row     = 0;



    while (at < text.size() && letters < 2 && text[at] >= 'A' && text[at] <= 'Z')
    {
        column = column * 26 + (size_t) (text[at] - 'A' + 1);
        at++;
        letters++;
    }

    while (at < text.size() && text[at] >= '0' && text[at] <= '9' && row <= kMaxRows)
    {
        row = row * 10 + (size_t) (text[at] - '0');
        at++;
    }

    if (letters == 0 || column > kMaxColumns || row == 0 || row > kMaxRows)
    {
        return false;
    }

    outColumn = column - 1;
    outRow    = row;
    outLength = at;

    return true;
}
