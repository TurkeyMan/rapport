// A list on a stack's page not shown yet has no height. Scrolled then (an app
// keeping its selected row in view as it fills every page's list), the
// list_view went to a row before its first, or past it, and stayed there: the
// page opened to a blank list, or one missing its first rows. Now the scroll's
// made once the list is sized:
// - scroll_to(0, nearest), one row and seven: row 0 at the top;
// - scroll_to(99, end): row 99 in view once the page shows;
// - set_row_offset(50, 0): row 50 at the top;
// - two asked for: the later one only;
// - the rows gone before the page shows: nothing scrolled, then row 0 at the
//   top as they come back.
// Shown without activating.
#include <rapport/rapport.h>
#include <windows.h>
#include <commctrl.h>

#include <cmath>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

#ifdef RAPPORT_TEST_BUILTIN_WIN32
RAPPORT_BUILTIN_BACKEND(win32);
#endif

namespace
{
int fails = 0;
void expect(bool ok, const std::string& what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++fails;
}
void pump()
{
    for (int round = 0; round < 10; ++round)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    }
}
struct rows_model : rap::list_model
{
    size_t rows = 0;
    using rap::list_model::notify_reset;
    size_t row_count() const override { return rows; }
    std::string text(size_t r, size_t) const override { return "Row " + std::to_string(r); }
};
std::string num(std::optional<float> v)
{
    return v ? std::to_string(int(std::lround(*v))) : std::string("none (out of view)");
}
}  // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    auto ui = rap::ui::load(argc, argv, {.backend = "win32"});
    if (!ui)
    {
        std::printf("no win32 backend: %s\n", ui.error().c_str());
        return 77;
    }
    using namespace rap::layout;
    using namespace rap::literals;
    // The list's page hidden, filled with `rows`, `act` on it, then its page
    // shown: `check` on it as it then is.
    auto run = [&](size_t rows, const std::function<void(rap::list&, rows_model&)>& act,
                   const std::function<void(rap::list&, rows_model&)>& check)
    {
        rows_model model;
        rap::stack* pages = nullptr;
        rap::list* list = nullptr;
        auto win = (*ui)->create(window{"List unsized",
                                        {stack{
                                            {"other", label{"Another page"}},
                                            {"list", vbox{rap::layout::list{{{"Name", {}, true}}, &model}.headers(false).row_height(40).bind(list).stretch()}},
                                        }
                                             .bind(pages)
                                             .stretch()}}
                                     .size(300_px, 300_px));
        if (!win || !pages || !list)
        {
            expect(false, "the window's made");
            return;
        }
        pages->show("other");
        win->show();
        pump();
        model.rows = rows;
        model.notify_reset();
        act(*list, model);
        pump();
        pages->show("list");
        pump();
        check(*list, model);
    };
    auto at = [](rap::list& l, size_t row, float want, const std::string& what)
    {
        const auto y = l.row_offset(row);
        expect(y && std::abs(*y - want) <= 1, what + ": row " + std::to_string(row) + " at " + num(y) + ", wanted " + num(want));
    };
    for (size_t n : {size_t(1), size_t(7)})
        run(n, [](rap::list& l, rows_model&) { l.select({0}); l.scroll_to(0); },
            [&](rap::list& l, rows_model&) { at(l, 0, 0, "scroll_to(0) of " + std::to_string(n)); });
    run(100, [](rap::list& l, rows_model&) { l.scroll_to(99, rap::scroll_align::end); },
        [&](rap::list& l, rows_model&) { expect(l.row_offset(99).has_value(), "scroll_to(99, end): row 99 at " + num(l.row_offset(99))); });
    run(100, [](rap::list& l, rows_model&) { l.set_row_offset(50, 0); },
        [&](rap::list& l, rows_model&) { at(l, 50, 0, "set_row_offset(50, 0)"); });
    run(100, [](rap::list& l, rows_model&) { l.scroll_to(99, rap::scroll_align::end); l.set_row_offset(20, 0); },
        [&](rap::list& l, rows_model&) { at(l, 20, 0, "the later of two"); });
    run(100,
        [](rap::list& l, rows_model& m)
        {
            l.scroll_to(99);
            m.rows = 0;
            m.notify_reset();
        },
        [&](rap::list& l, rows_model& m)
        {
            m.rows = 7;
            m.notify_reset();
            pump();
            at(l, 0, 0, "rows gone, then back");
        });
    std::printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
