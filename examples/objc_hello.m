/*
 * Objective-C under tvm: messages Foundation classes only, the case the
 * ulinker's selector registration supports (macho64_objc_fixup). Covers the
 * __objc_stubs sends, a direct @selector() load and @"literals".
 *
 *   python3 build.py -t examples
 *   ./output/macos-arm64/bin/tvm ./output/macos-arm64/bin/objc_hello
 */

#import <Foundation/Foundation.h>
#include <stdio.h>

int main(void)
{
    @autoreleasepool {
        NSString *greeting = [@"hello" stringByAppendingString:@" from objc"];
        printf("%s\n", [greeting UTF8String]);
        printf("class: %s\n", [NSStringFromClass([greeting class]) UTF8String]);

        NSArray *words = [greeting componentsSeparatedByString:@" "];
        printf("words: %lu\n", (unsigned long)[words count]);

        NSMutableDictionary *lengths = [NSMutableDictionary dictionary];
        for (NSString *word in words)
            lengths[word] = @([word length]);

        // @selector() is a selref the compiler loads directly, without a stub
        NSArray *sorted = [[lengths allKeys] sortedArrayUsingSelector:@selector(compare:)];
        for (NSString *word in sorted)
            printf("  %s = %s\n", [word UTF8String], [[lengths[word] stringValue] UTF8String]);
    }
    return 0;
}
