// Switching between pages of different heights must leave the divider
// where the user put it. Let AppKit lay out each page before measuring.
#include <rapport/rapport.h>

#ifdef RAPPORT_TEST_BUILTIN_COCOA
RAPPORT_BUILTIN_BACKEND(cocoa);
#endif

int main(int argc, char** argv)
{
    auto ui = rap::ui::load(argc, argv, {.backend = "cocoa"});
    if (!ui) return 1;
    using namespace rap::layout;
    rap::splitter* split = nullptr;
    rap::tabs* pages = nullptr;
    auto win = (*ui)->create(window{
        "Tabs",
        {splitter{rap::orientation::vertical, text_view{}.stretch(),
                  tabs{page{"Tall", vbox{text_view{}.height(180_px).stretch()}},
                       page{"Short", vbox{text_view{}.height(48_px).stretch()}}}
                      .bind(pages)
                      .stretch()}
             .bind(split)}}.size(640_px, 600_px));
    win->show();
    split->set_sizes({240, 320});
    std::vector<float> sizes;
    auto timer = (*ui)->timer(50, true,
                              [&]
                              {
                                  if (sizes.empty())
                                  {
                                      sizes = split->sizes();
                                      if (sizes.size() != 2 || sizes[0] != 240)
                                          return (*ui)->quit(2);
                                      pages->set_current(1);
                                  }
                                  else if (split->sizes() != sizes)
                                      (*ui)->quit(3);
                                  else if (pages->current() == 1)
                                      pages->set_current(0);
                                  else
                                      (*ui)->quit();
                              });
    return (*ui)->run();
}
