#include <rapport/sys.h>

#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace rap::sys
{
std::vector<std::string> preferred_languages()
{
    @autoreleasepool
    {
        std::vector<std::string> languages;
        for (NSString* tag in NSLocale.preferredLanguages) languages.emplace_back(tag.UTF8String);
        return languages;
    }
}

std::expected<void, std::string> move_to_trash(const std::vector<std::filesystem::path>& paths)
{
    @autoreleasepool
    {
        for (const auto& path : paths)
        {
            NSURL* url = [NSURL fileURLWithFileSystemRepresentation:std::filesystem::absolute(path).c_str()
                                                        isDirectory:NO relativeToURL:nil];
            NSError* error = nil;
            if (![NSFileManager.defaultManager trashItemAtURL:url resultingItemURL:nil error:&error])
                return std::unexpected(std::string(error.localizedDescription.UTF8String));
        }
        return {};
    }
}

namespace
{
thread_local std::string last_error;

NSString* text(std::string_view bytes)
{
    return [[NSString alloc] initWithBytes:bytes.data() length:bytes.size() encoding:NSUTF8StringEncoding];
}

NSMutableDictionary* query(std::string_view name)
{
    last_error.clear();
    return [@{(id)kSecClass: (id)kSecClassGenericPassword,
              (id)kSecAttrService: NSBundle.mainBundle.bundleIdentifier ?: NSProcessInfo.processInfo.processName,
              (id)kSecAttrAccount: text(name)} mutableCopy];
}

bool check(OSStatus status)
{
    if (status == errSecSuccess) return true;
    NSString* reason = CFBridgingRelease(SecCopyErrorMessageString(status, nullptr));
    last_error = reason ? reason.UTF8String : "Keychain error " + std::to_string(status);
    return false;
}
}  // namespace

const std::string& secret_error() { return last_error; }

bool store_secret(std::string_view name, std::string_view secret, std::string_view label)
{
    @autoreleasepool
    {
        NSMutableDictionary* key = query(name);
        NSDictionary* value = @{(id)kSecValueData: [NSData dataWithBytes:secret.data() length:secret.size()],
                                (id)kSecAttrLabel: text(label.empty() ? name : label)};
        OSStatus status = SecItemUpdate((__bridge CFDictionaryRef)key, (__bridge CFDictionaryRef)value);
        if (status != errSecItemNotFound) return check(status);
        [key addEntriesFromDictionary:value];
        return check(SecItemAdd((__bridge CFDictionaryRef)key, nullptr));
    }
}

std::optional<std::string> load_secret(std::string_view name)
{
    @autoreleasepool
    {
        NSMutableDictionary* key = query(name);
        key[(id)kSecReturnData] = @YES;
        CFTypeRef result = nullptr;
        OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)key, &result);
        if (status == errSecItemNotFound || !check(status)) return std::nullopt;
        NSData* value = CFBridgingRelease(result);
        return std::string(static_cast<const char*>(value.bytes), value.length);
    }
}

bool erase_secret(std::string_view name)
{
    @autoreleasepool
    {
        OSStatus status = SecItemDelete((__bridge CFDictionaryRef)query(name));
        return status == errSecItemNotFound || check(status);
    }
}

}  // namespace rap::sys
