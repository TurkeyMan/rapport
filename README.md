# rapport

Rapport is a portable platform toolkit abstraction; making desktop apps feel native everywhere.

Write your application once, in modern C++, and rapport presents it through
each platform's own toolkit: Win32 on Windows, AppKit on macOS, and GTK or Qt on Linux, chosen
to match the desktop it runs on. Your users get the real thing: native
controls, menus, dialogs, keyboard handling and accessibility, looking and
behaving exactly as they expect. You get one clean API.

```cpp
#include <rapport/rapport.h>

int main(int argc, char** argv)
{
    auto ui = rap::ui::load(argc, argv);  // the toolkit for this desktop
    if (!ui) return 1;

    rap::label* greeting = nullptr;
    using namespace rap::layout;
    auto win = (*ui)->create(dialog{"Hello", {
        vbox{
            label{"What's your name?"},
            entry{}.placeholder("Name").on_changed(
                [&](const std::string& name) { greeting->set_text("Hello, " + name + "!"); }),
            label{}.bind(greeting),
            buttons{ok, cancel},
        }}});
    win->on_finished([&](rap::dialog_role) { (*ui)->quit(); });
    win->show();
    return (*ui)->run();
}
```

## Principles

- **Lightning fast.** No web runtime, no garbage collector, no layers of
  emulation: just your code and the platform's own toolkit. Apps start in an
  instant, stay small, and every scroll, drag and keystroke keeps pace with
  the display, at 60 Hz or 240 Hz and beyond. Responsiveness isn't an
  afterthought; it's the point.
- **Native, never imitation.** rapport drives each platform's real widgets.
  No web views, no custom-drawn lookalikes.
- **Declarative.** You describe what the interface is; rapport takes care of
  each platform's conventions for spacing, alignment and dialog layout.
- **More than UI.** The platform services a desktop app needs, behind the
  same portable API.
- **Light.** Plain C++ and CMake, with nothing to ship beyond the toolkit the
  platform already has.

## Building on macOS

Use Xcode 27 on macOS 27. The experimental Cocoa backend uses AppKit.
The core uses FSEvents, Image I/O and Keychain.

```sh
brew install cmake ninja
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAPPORT_STATIC=ON
cmake --build build --target rapport-demo rapport-frame rapport-canvas
build/bin/rapport-frame --cycle
build/bin/rapport-demo
build/bin/rapport-canvas
```

The preview covers these three examples and Tortilla's Git workflows.
It supports painted table cells, row checkboxes, outline views, search fields,
menus, split views and document tabs. Tables support dragging rows and cell
labels, and windows can accept files. Printing and the full gallery are pending.

### Finder Sync

On macOS, pass `MACOS_BUNDLE` to `rapport_add_shell_extension` with the
app's CMake target. Use the app's bundle identifier as `ID`. Enable
Objective-C++ in the host project and link the app to `rapport::shell_finder`.
Rapport embeds a sandboxed Finder Sync extension and a private XPC service
in the bundle. The service hosts the same `rap::shell::provider` used by
the other platforms.

Implement `monitored_directories()` to choose where Finder asks for menus
and badges. Pass the provider's PNG icons in `MACOS_RESOURCES`. Call
`rap::shell::monitored_directories_changed()` when the list changes and
`rap::shell::show_finder_settings()` to let the user enable the extension.
The provider can use `rap::shell::host_executable()` to launch the app.
Use `<target>-probe --configuration` to inspect the directories and badges.

The nested bundles use ad hoc signing by default. For a signed build, set
`MACOS_SIGN_IDENTITY` and sign the host after adding the extension.

## Known limitations

- The macOS port has no GPU backend or Open With chooser.

- GTK 3 on Wayland at fractional scales draws at the next whole scale and
  the compositor scales it down: the right size, slightly soft. GTK 4 and Qt
  are exact. See [docs/gtk3-fractional-scale.md](docs/gtk3-fractional-scale.md).
- GTK 4 lays widgets out in logical pixels, so at a fractional scale one can
  start part way into a device pixel. rapport moves canvas, list cell and
  icon painting onto whole pixels, but GTK clips each cell at its own
  edges: where two painted rows meet inside a pixel, that pixel row is
  blended (a faint seam in a line running down a column). Rows partly
  scrolled out of view can stay off the grid until they next draw.

## Licence

MIT: see [LICENSE](LICENSE).
