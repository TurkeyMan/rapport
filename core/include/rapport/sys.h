// rap::sys: the few OS services an application needs beside its UI, with
// one API on Linux, macOS and Windows. Standard C++ and OS services,
// independent of the UI toolkit. Strings are UTF-8 everywhere. Paths are
// std::filesystem::path (wide on Windows, converted at the edges here).
//
// Part of librapport but independent of the backend: callable before a Ui is
// loaded and from any thread. The core uses it to find and load backends.
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rap
{
enum class pixel_format;  // widgets.h
}

namespace rap::sys
{

// -- strings, paths -----------------------------------------------------------

// UTF-8 to path and back (fs::path's own conversions use the ANSI code page
// on Windows).
std::filesystem::path path_from_utf8(std::string_view utf8);
std::string path_to_utf8(const std::filesystem::path&);

// An environment variable, UTF-8. Empty optional if unset.
std::optional<std::string> env(const char* name);

// -- files --------------------------------------------------------------------

// fopen for any path (wide on Windows).
std::FILE* fopen(const std::filesystem::path&, const char* mode);

// Moves files or folders to the desktop's trash, where the user can restore
// them: the Recycle Bin on Windows (silently; a drive without one deletes
// for good, as Explorer's own silent delete does), Trash on macOS, the Linux
// trash every file manager shares ($XDG_DATA_HOME/Trash, or .Trash-<uid> at
// the top of another filesystem). Stops at the first that fails.
std::expected<void, std::string> move_to_trash(const std::vector<std::filesystem::path>&);

// -- locations ----------------------------------------------------------------

// The running executable, absolute.
std::filesystem::path executable_path();

// Per-user directories for `app`, created on first use:
//   config: $XDG_CONFIG_HOME/app   or %APPDATA%\app
//   cache:  $XDG_CACHE_HOME/app    or %LOCALAPPDATA%\app\cache
//   data:   $XDG_DATA_HOME/app     or %LOCALAPPDATA%\app
std::filesystem::path config_dir(std::string_view app);
std::filesystem::path cache_dir(std::string_view app);
std::filesystem::path data_dir(std::string_view app);

// -- language -----------------------------------------------------------------

// The user's languages for the UI, most preferred first, as BCP 47 tags
// ("de-AT", "en-US"): Windows' preferred UI languages; elsewhere LANGUAGE,
// then LC_ALL, LC_MESSAGES and LANG ("C" and "POSIX" are none). On macOS,
// fall back to the system language preferences. Empty when nothing says.
std::vector<std::string> ui_languages();

// -- shared libraries ---------------------------------------------------------

// A dynamically loaded library (dlopen / LoadLibrary). Move-only; unloads
// when destroyed unless released.
class library
{
public:
    // `name` is a file name searched the platform's way ("libfoo.so.1",
    // "foo-1.dll") or a path.
    static std::expected<library, std::string> open(const std::filesystem::path& name);

    library() = default;
    library(library&& other) noexcept
        : handle_(std::exchange(other.handle_, nullptr))
    {
    }
    library& operator=(library&& other) noexcept;
    library(const library&) = delete;
    library& operator=(const library&) = delete;
    ~library();

    explicit operator bool() const { return handle_ != nullptr; }
    void* symbol(const char* name) const;
    template <class Fn>
    Fn* function(const char* name) const
    {
        return reinterpret_cast<Fn*>(symbol(name));
    }
    // Keep it loaded for the life of the process.
    void release() { handle_ = nullptr; }

private:
    explicit library(void* h)
        : handle_(h)
    {
    }
    void* handle_ = nullptr;
};

// Whether `name` would be found by library::open, judged by the file being
// on the loader's search path. A few stats, no load: use it to decide what
// to offer before paying for the load.
bool library_installed(std::string_view name);

// -- processes ----------------------------------------------------------------

// How Process starts a child.
struct process_options
{
    std::filesystem::path dir;  // working directory; empty: the caller's
    // Set in the child's environment, replacing any inherited value.
    std::vector<std::pair<std::string, std::string>> env;
    // false: stderr goes to the null device, so warnings can't mix into
    // output that is parsed.
    bool merge_stderr = true;
};

// A child process with stdin from the null device and stdout and stderr
// merged into one pipe, or stderr discarded (no console window on
// Windows). read() and wait() belong to one thread; kill() may be called
// from any thread at any time, before or after the process exits, and also
// ends anything the child started (its process group; a job object on
// Windows). Destroying a process that wasn't waited for kills it and reaps
// it.
class process
{
public:
    using options = process_options;

    struct result
    {
        int exit_code = -1;
        std::string output;  // stdout and stderr interleaved
    };

    // `program` is searched on PATH unless it is a path; `args` follow it.
    static std::expected<std::unique_ptr<process>, std::string>
    start(std::string_view program, std::span<const std::string> args, const options& = {});

    // Starts, reads all output and waits.
    static std::expected<result, std::string>
    run(std::string_view program, std::span<const std::string> args, const options& = {});

    process(const process&) = delete;
    process& operator=(const process&) = delete;
    ~process();

    // Blocks for output; 0 once the child closed it (normally on exit).
    std::size_t read(char* buf, std::size_t size);
    // Waits for the exit and returns its code; a POSIX signal death is
    // 128 + signal; -1 when the exit can't be known (the child reaped by
    // someone else, as with SIGCHLD ignored). Read the output to the end first, or a child blocked on a
    // full pipe never exits. Repeated calls return the same code.
    int wait();
    void kill();

private:
    struct impl;
    explicit process(std::unique_ptr<impl>);
    std::unique_ptr<impl> impl_;
};

// -- watching folders ---------------------------------------------------------

// What changed in a watched folder, file by file.
struct file_event
{
    enum class kind
    {
        added,     // a new file (or folder), or one moved into the folder
        removed,   // deleted, or moved out of the folder
        modified,  // its content (or size, or time) changed
        renamed,   // within the folder: old_path to path
    };
    kind what = kind::modified;
    std::filesystem::path path;      // absolute
    std::filesystem::path old_path;  // renamed: the name before
};

struct watch_batch
{
    std::vector<file_event> events;
    // The system dropped events (its buffer overflowed): what's in the
    // folder must be looked at again.
    bool overflow = false;
};

struct watch_options
{
    bool recursive = false;  // the folders inside too
    // Events of a file are held until it has been quiet this long, then
    // arrive as one: a file being written comes once, when it's done. Its
    // first kind holds (added, then modified, arrives as added); added then
    // removed comes to nothing. Zero passes events as they come.
    std::chrono::milliseconds settle{0};
};

// Watch a folder with ReadDirectoryChangesW on Windows, inotify on Linux
// or FSEvents on macOS. Callbacks run serially in the background. Destroy
// the watch on the UI or another owner thread to wait for callbacks to end.
// Destroying it from its own callback is fatal. A move across the folder's
// edge is removed or added. FSEvents also reports renames as separate ends.
class directory_watch
{
public:
    static std::expected<std::unique_ptr<directory_watch>, std::string>
    start(const std::filesystem::path& folder, const watch_options&, std::function<void(watch_batch)> changed);
    ~directory_watch();
    directory_watch(const directory_watch&) = delete;
    directory_watch& operator=(const directory_watch&) = delete;

    struct impl;

private:
    explicit directory_watch(std::unique_ptr<impl>);
    std::unique_ptr<impl> impl_;
};

// -- mapped files -------------------------------------------------------------

// A file mapped into memory, for caches the OS pages in on demand. Map a
// file read-only, or read-write to grow it in place: resize() may move the
// mapping, so data structures inside it should link by offset, not pointer.
// Pages written through data() reach the file in the OS's own time, or at
// flush(). Move-only.
class mapped_file
{
public:
    enum class mode
    {
        read,
        read_write,  // creates the file if missing
    };

    static std::expected<mapped_file, std::string> open(const std::filesystem::path&, mode);

    mapped_file() = default;
    mapped_file(mapped_file&& other) noexcept;
    mapped_file& operator=(mapped_file&& other) noexcept;
    mapped_file(const mapped_file&) = delete;
    mapped_file& operator=(const mapped_file&) = delete;
    ~mapped_file();

    explicit operator bool() const { return file_ != no_file; }
    std::byte* data() { return data_; }
    const std::byte* data() const { return data_; }
    std::size_t size() const { return size_; }

    // Read-write only: sets the file's length (new bytes are zero) and
    // remaps it. Grow in large steps; each call costs a remap.
    std::expected<void, std::string> resize(std::size_t size);
    // Read-write only: writes changed pages to disk before returning.
    std::expected<void, std::string> flush();

    // An exclusive advisory lock on the whole file, across processes; false
    // if another process holds it, or if the filesystem can't lock (WSL paths
    // seen from Windows, some network shares). Released by unlock() or on
    // close.
    bool try_lock();
    void unlock();

private:
    std::expected<void, std::string> map();
    void unmap();

    static constexpr std::intptr_t no_file = -1;  // INVALID_HANDLE_VALUE, or no fd
    std::intptr_t file_ = no_file;                // HANDLE or fd
#ifdef _WIN32
    void* mapping_ = nullptr;  // the file mapping object's HANDLE
#endif
    mode mode_ = mode::read;
    std::byte* data_ = nullptr;
    std::size_t size_ = 0;
};

// -- threads, memory ----------------------------------------------------------

// Let the calling thread yield to the UI and other foreground work.
void lower_thread_priority();

// Memory the system could hand out without swapping; 0 if unknown.
std::size_t available_memory();

// -- the desktop --------------------------------------------------------------

// Opens a file or folder with its default program, without waiting.
bool open_path(const std::filesystem::path&);
// Opens a web address (https:, mailto:) in the user's browser or mail
// program, without waiting.
bool open_url(std::string_view url);
// The system's "Open with" chooser for a file: Windows' SHOpenWithDialog
// (modal over the app's window in front, returning once it's closed; it can
// make a program the type's default); elsewhere, without waiting, the desktop portal's
// OpenURI asked to ask (xdg-desktop-portal 1.x, interface version 3), over
// D-Bus through gio, loaded at run time. False if it couldn't be shown.
// May wait for D-Bus to start the portal (up to 5 s).
bool open_with(const std::filesystem::path&);
// Whether open_with has a chooser to show: always on Windows, never on macOS,
// on Linux whether the portal's OpenURI answers, asked once and remembered.
bool open_with_available();
// Shows the file manager at the item, selected where the platform can
// (Explorer, Finder, FileManager1 on Linux: Dolphin, Nautilus, Nemo, Thunar),
// else at its folder.
bool reveal(const std::filesystem::path&);

// -- http ---------------------------------------------------------------------

using http_headers = std::vector<std::pair<std::string, std::string>>;

// Where an http(s) URL goes: what credentials are tied to. The scheme and
// host in lower case, the host's one trailing dot dropped, an IPv6 literal
// in its brackets, and the port spelt out (80, 443 when none is given).
struct origin
{
    std::string scheme;  // "http" or "https"
    std::string host;    // "example.com", "[::1]"
    std::uint16_t port = 0;

    std::string str() const;  // "https://example.com:443"
    bool operator==(const origin&) const = default;
};
// The origin of an absolute http: or https: URL, user:pass@ skipped; none
// for any other scheme, a relative or malformed URL, an empty or odd host
// (only letters, digits, "-._~" and UTF-8, or an IPv6 literal) or a port
// that isn't 1-65535. http_request refuses a URL without one, first or
// redirected to.
std::optional<origin> url_origin(std::string_view url);

struct http_response
{
    int status = 0;        // 0: no response (no connection, TLS failure, cancelled)
    std::string body;      // decompressed
    http_headers headers;  // the final response's, names as sent
    std::string url;       // where it came from, after any redirects
    std::string error;     // why there's no response, or why the body was cut short
};

// What to do with a redirect (http_options::on_redirect).
enum class redirect_action
{
    follow,                      // as without the callback
    follow_without_credentials,  // and none of the request's credentials, from this hop on
    stop,                        // don't: the 3xx itself is the response
};

struct http_options
{
    // Authorization, Accept, User-Agent, ... Authorization and Cookie go only
    // to the scheme, host and port asked for: a redirect elsewhere (a signed
    // download on a storage host) goes on without them.
    http_headers headers;
    // The whole request's limit, redirects and all; or, with `stall` set,
    // only connecting's (each hop's).
    std::chrono::milliseconds timeout{15000};
    // Set: no limit on the whole, but fails when no data comes for this long
    // (a large download on a slow line).
    std::chrono::milliseconds stall{0};
    std::size_t max_bytes = std::size_t(4) << 20;  // a longer body is cut short; 0: no limit
    const std::atomic<bool>* cancelled = nullptr;  // checked as data arrives
    // Set: the final response's body goes here, piece by piece, rather than
    // into http_response::body (max_bytes doesn't apply); false stops it,
    // the response then saying why ("stopped").
    std::function<bool(std::string_view)> sink;
    // As the body arrives: bytes so far, and of how many (the Content-Length,
    // when it's given and the body isn't compressed on the way).
    std::function<void(std::uint64_t received, std::optional<std::uint64_t> total)> progress;
    // Each redirect, before it's followed: where from (the URL that answered
    // with it), where to and its status. Both are URLs as they're sent, the
    // same on every transport: absolute, their paths' "." and ".." segments
    // taken out ("/orgA/../orgB/x" is "/orgB/x", as it goes on the wire,
    // the first request's URL too), no fragment; a Location of a fragment
    // alone, or empty, the same path and query again. (Percent-escapes are
    // as sent: "%2e%2e" isn't a "..".) Only for a hop that may be followed
    // at all: one to an unsupported URL, or past the redirect limit, fails
    // as ever without a call. Unset: every one followed, as ever.
    // The request's credentials are what the caller gives it: Authorization,
    // Cookie and Proxy-Authorization in `headers`, and the URL's userinfo
    // ("http://user:pw@host/", which libcurl sends as credentials). Those
    // of the proxy configuration (the environment's http_proxy or
    // https_proxy, user:pw in its URL, on libcurl; the system's or
    // automatic proxy settings on WinHTTP) aren't the request's but the
    // machine's way to the network: they go to the proxy on every hop,
    // whatever this returns (without them a hop behind an authenticating
    // proxy is a 407), and never to an origin. (On libcurl they're sent in
    // place of a Proxy-Authorization in `headers`.)
    //  follow: as without it. Authorization, Cookie and the URL's userinfo
    //    still go only while the hops stay at the first request's origin;
    //    this can't send them elsewhere (to_url is told without the
    //    userinfo). The caller's Proxy-Authorization (the proxy's, not the
    //    origin's) goes on to any origin, as ever.
    //  follow_without_credentials: the request's credentials (Authorization,
    //    Cookie, the caller's Proxy-Authorization and the URL's userinfo;
    //    to_url as told, less that) stay off this hop and every later one,
    //    back at the first origin too (a host shared by tenants:
    //    dev.azure.com/orgA to /orgB). The proxy configuration's still go
    //    to the proxy.
    //  stop: the 3xx is the response (its status, headers with Location, and
    //    body), not an error.
    // Called on the thread that called http_request (a worker's, as the
    // request blocks), before the next hop's sent: it mustn't wait on the UI
    // thread if that's waiting for the request. An exception from it fails
    // the request (http_response::error), the hop not sent.
    std::function<redirect_action(std::string_view from_url, std::string_view to_url, int status)> on_redirect;
};

// An HTTP(S) request, blocking: for a worker thread. TLS, certificates and
// proxies are the platform's: WinHTTP on Windows; elsewhere libcurl, loaded
// when first used (without it, the response says so). The body is sent as it
// is, its Content-Type among the options' headers. A response is a response
// whatever its status: a 400 comes with its body. Redirects (up to 10): a 307
// or 308 sends the body again, a 301, 302 or 303 goes on as a GET. Only
// http: and https: URLs, first or redirected to (see url_origin): a redirect
// elsewhere (file:, ftp:) fails, with no body.
http_response http_request(std::string_view method, const std::string& url,
                           std::string_view body = {}, const http_options& = {});
http_response http_get(const std::string& url, const http_options& = {});
// A GET into a file: written as `to` with ".part" added, renamed to `to`
// once whole and the status is 2xx, removed otherwise. The response has no
// body; options.sink is its own.
http_response http_download(const std::string& url, const std::filesystem::path& to,
                            const http_options& = {});

// Whether the connection now is metered (charged by data, roaming, past a
// cap), as the system has it: Windows' network cost; elsewhere
// NetworkManager's, over D-Bus through gio, loaded when first used. False
// when it can't tell. A quick query: fine before each background download.
bool network_metered();
// Whether the system reaches the internet: false only when it says it
// doesn't (no connection, a captive portal, a local network only), so a
// failure can be put down to being offline; true when it can't tell.
bool network_online();

// -- secrets ------------------------------------------------------------------

// The user's keychain, for tokens and passwords: Windows' Credential Manager
// (a generic credential, kept on this machine for this user), macOS Keychain,
// or Linux Secret Service (GNOME Keyring, KWallet, KeePassXC) via libsecret,
// loaded when first used. Blocking, and the keychain may ask to be unlocked:
// for a worker thread. Names are the caller's: start them with the app's
// name ("tortilla:github.com:someone"), as keychain programs list them.

// Stores (or replaces) it. label: what keychain programs show, the name
// when empty. False when it couldn't be: secret_error() says why.
bool store_secret(std::string_view name, std::string_view secret, std::string_view label = {});
// nullopt both when there's none and when the keychain couldn't be read
// (locked, the unlock prompt dismissed, no keychain): secret_error() is empty
// only for the first.
std::optional<std::string> load_secret(std::string_view name);
// True when it's gone, including when there was none.
bool erase_secret(std::string_view name);
// Why this thread's last store, load or erase failed; empty when it didn't.
const std::string& secret_error();

// -- images -------------------------------------------------------------------

struct decoded_image
{
    int width = 0, height = 0;
    rap::pixel_format format{};  // as the platform decodes it; ui::create_image takes either
    std::vector<uint8_t> pixels;  // rows of width * 4 bytes, top first
};

// PNG, JPEG, GIF, BMP, ... in memory, decoded by the platform: WIC on
// Windows, Image I/O on macOS, gdk-pixbuf on Linux (loaded on first use).
// For bytes from anywhere, the network included: an image over 8192 px on a
// side or 64 Mpx is refused before its pixels are allocated. The first frame
// only; EXIF orientation isn't applied. Any thread.
std::optional<decoded_image> decode_image(std::span<const uint8_t> bytes);

}  // namespace rap::sys
