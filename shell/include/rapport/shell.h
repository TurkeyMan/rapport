// rapport shell: an app's entries in the file manager's context menu, and
// badges on its icons, through each platform's own extension point
// (badges: Explorer, Finder, Nautilus, Nemo, Caja and Dolphin).
//
// An app writes a provider, built with rapport_add_shell_extension() into an
// extension the file manager loads: a COM DLL for Explorer, a Finder Sync
// extension with a private service on macOS, a plugin each for Nautilus,
// Nemo, Caja, Thunar and Dolphin. Outside macOS it runs inside the file
// manager's process, so it stays small: no toolkit, no slow UI work, and
// nothing that throws past it (the adapters catch, but a crash takes the file
// manager down). Choosing an item usually launches the app with launch().
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rap::shell
{

// What was right-clicked.
struct selection
{
    std::vector<std::filesystem::path> paths;  // the items; empty on a background
    std::filesystem::path folder;              // the folder they're in, or the background's
    bool background = false;                   // a right-click on a folder's empty space
    bool extended = false;                     // Shift held: room for the rarer entries
};

struct menu_item
{
    std::string id;     // handed back to invoke(); unique within one menu
    std::string label;  // UTF-8; '&' marks the mnemonic; empty for a separator
    // An image file (.ico, .png) relative to resource_dir(); on Linux, also an
    // icon theme's name, which picks the size and scale the menu needs.
    std::string icon;
    bool enabled = true;
    std::vector<menu_item> submenu;

    static menu_item separator() { return {}; }
    bool is_separator() const { return label.empty() && submenu.empty(); }
};

// A badge an extension can put on file icons, declared once.
struct badge_kind
{
    std::string id;
    // As menu_item::icon. On Windows an .ico the size of a file icon, the
    // badge drawn in its corner and the rest transparent: Explorer lays it
    // over the file's icon at whatever size it draws.
    std::string icon;
    int priority = 0;  // the higher wins where a platform shows only one
};

// One provider serves one request (a menu, then the chosen item), so it needs
// no locking; anything shared between requests must be thread-safe, since
// file managers ask from more than one thread.
class provider
{
public:
    virtual ~provider() = default;

    virtual std::vector<menu_item> menu(const selection&) = 0;
    virtual void invoke(std::string_view id, const selection&) = 0;

    // Finder Sync asks for menus and badges under these absolute paths.
    // The default leaves only the toolbar available.
    virtual std::vector<std::filesystem::path> monitored_directories() const { return {}; }

    // The same every time: Windows registers them when the extension is
    // installed (at most 15, an Explorer limit shared with other apps).
    virtual std::vector<badge_kind> badge_kinds() const { return {}; }
    // A badge_kind id, or empty. Asked for every icon drawn, by each badge
    // kind in turn and from several threads at once, on one provider kept
    // for the purpose: answer from a cache, thread-safely, never by doing
    // the work.
    virtual std::string badge(const std::filesystem::path&) { return {}; }

    // Badges that changed: their paths, or none for any of them.
    using badges_changed = std::function<void(std::vector<std::filesystem::path>)>;
    // Finder and the Linux file managers ask for a file's badge again only when told
    // to, which only the extension can: it calls this once, on the provider
    // badge() is asked of, before asking. The provider then watches as it
    // can and calls `changed` from any thread, for as long as the process
    // runs; it mustn't block. Explorer is told by the app itself
    // (SHChangeNotify), and never calls it.
    virtual void watch_badges(badges_changed changed) { (void)changed; }
};

#ifdef __APPLE__
// For the containing app. Finder manages whether the extension is enabled.
void show_finder_settings();
void monitored_directories_changed();

// For the provider in the XPC service. Empty outside the app bundle.
std::filesystem::path host_executable();
#endif

// The extension's own directory. On Windows its icons and its app sit beside
// it; on Linux it's the file manager's plugin directory, holding nothing else
// of the app's.
std::filesystem::path module_dir();

// Where menu_item::icon and badge_kind::icon are found: module_dir() on
// Windows, the RESOURCE_DIR given to rapport_add_shell_extension() elsewhere.
std::filesystem::path resource_dir();

// Starts a program and doesn't wait for it; args don't include the program.
bool launch(const std::filesystem::path& program, const std::vector<std::string>& args,
            const std::filesystem::path& working_dir = {});

// Defined by the app, with RAPPORT_SHELL_PROVIDER(type).
std::unique_ptr<provider> make_provider();

#define RAPPORT_SHELL_PROVIDER(type)                                                               \
    std::unique_ptr<::rap::shell::provider> rap::shell::make_provider()                            \
    {                                                                                              \
        return std::make_unique<type>();                                                           \
    }

// The extension's identity, from rapport_add_shell_extension().
struct extension_info
{
    const char* name;           // shown where the platform names extensions
    const char* id;             // reverse-DNS, e.g. org.example.App
    const char* windows_clsid;  // "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}"
    const char* resource_dir;   // absolute; empty for module_dir()
    // Windows 11's top-level menu entry (an IExplorerCommand), named in the
    // app's package manifest; empty for none.
    const char* windows_command_clsid;
};
extern const extension_info this_extension;

// For the app (or its installer): registers the extension module at `module`
// with the file manager. On Windows, `user` is this user only (HKCU, no
// elevation), and `machine` is every user (HKLM, elevated, as an installer
// does); badges need `machine`, Explorer reading its overlays from HKLM
// only, and show from the next sign-in. On Linux the plugins load only from system directories, so there
// it's the package's job, and these return false.
enum class scope
{
    user,
    machine,
};
bool install(const std::filesystem::path& module, scope = scope::user);
bool uninstall(const std::filesystem::path& module, scope = scope::user);

}  // namespace rap::shell
