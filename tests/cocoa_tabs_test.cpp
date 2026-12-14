// Switching between pages of different heights must leave the divider
// where the user put it. Let AppKit lay out each page before measuring.
#include <rapport/rapport.h>

#include <cstdio>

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
                       page{"Short", vbox{text_view{}.height(48_px).stretch()}},
                       page{"Build", vbox{label{"Checking..."}}}.visible(false)}
                      .bind(pages)
                      .stretch()}
             .bind(split)}}.size(640_px, 600_px));
    win->show();
    split->set_sizes({240, 320});
    std::vector<float> sizes;
    int step = 0;
    auto timer = (*ui)->timer(50, true,
                              [&]
                              {
                                  if (!sizes.empty() && split->sizes() != sizes)
                                  {
                                      std::fprintf(stderr, "Divider moved at step %d\n", step);
                                      return (*ui)->quit(3);
                                  }
                                  switch (step++)
                                  {
                                  case 0:
                                      sizes = split->sizes();
                                      if (sizes.size() != 2 || sizes[0] != 240)
                                          return (*ui)->quit(2);
                                      pages->set_current(1);
                                      break;
                                  case 1: pages->set_current(0); break;
                                  case 2: pages->set_page_visible(2, true); break;
                                  case 3: pages->set_current(2); break;
                                  case 4: pages->set_page_visible(2, false); break;
                                  default: (*ui)->quit();
                                  }
                              });
    return (*ui)->run();
}
