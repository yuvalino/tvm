/*
 * Objective-C under tvm's linker.
 *
 * This image is loaded by ulinker, not by dyld, so libobjc never sees it and
 * never runs map_images over it. Its __objc_selrefs slots are registered by
 * the linker's own pass (macho64_objc_fixup); without that pass every message
 * below is sent with a selector the runtime has never heard of, and the first
 * one aborts the process.
 *
 * It messages only classes libobjc already knows, which is the case the
 * linker supports: it declares no Objective-C classes or categories of its
 * own. The sends cover both of the shapes the compiler emits -- the
 * __objc_stubs calls ("_objc_msgSend$length") and a plain @selector() load --
 * along with @"literals" (__cfstring, whose isa is an ordinary bound import),
 * boxed numbers, subscripting and fast enumeration.
 *
 *   build: python3 build.py -t examples
 *   run:   ./output/macos-arm64/bin/tvm ./output/macos-arm64/bin/objc_hello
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
