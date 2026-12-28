// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#import <Foundation/Foundation.h>
#include <string>
#include <string_view>

namespace fw {
static_assert(sizeof(wchar_t) == 4);

inline std::wstring wide(NSString* text) {
    NSData* data = [text dataUsingEncoding:NSUTF32LittleEndianStringEncoding allowLossyConversion:YES];
    std::wstring result(data.length / sizeof(wchar_t), L'\0');
    [data getBytes:result.data() length:result.size() * sizeof(wchar_t)];
    return result;
}
inline NSString* native(std::wstring_view text) {
    NSString* result = [[NSString alloc] initWithBytes:text.data() length:text.size() * sizeof(wchar_t)
                                              encoding:NSUTF32LittleEndianStringEncoding];
    return result ? result : @"";
}
} // namespace fw
