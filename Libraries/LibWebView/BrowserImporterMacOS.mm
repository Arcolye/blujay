/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWebView/BrowserImporter.h>

#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace WebView {

Optional<ByteString> retrieve_browser_safe_storage_password(StringView storage_key_name)
{
    if (storage_key_name.is_empty())
        return {};

    @autoreleasepool {
        NSString* service = [[NSString alloc] initWithBytes:storage_key_name.characters_without_null_termination()
                                                     length:storage_key_name.length()
                                                   encoding:NSUTF8StringEncoding];
        if (!service)
            return {};

        NSDictionary* query = @{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: service,
            (__bridge id)kSecReturnData: @YES,
            (__bridge id)kSecMatchLimit: (__bridge id)kSecMatchLimitOne,
        };

        CFTypeRef result = nullptr;
        OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
        if (status != errSecSuccess || !result)
            return {};

        NSData* data = (__bridge_transfer NSData*)result;
        if (![data isKindOfClass:[NSData class]] || data.length == 0)
            return {};

        return ByteString { reinterpret_cast<char const*>(data.bytes), static_cast<size_t>(data.length) };
    }
}

}
