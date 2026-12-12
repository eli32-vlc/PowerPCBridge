// Small executable copied into each application shortcut. Launch Services
// will not start a shell script as a bundle's main program, so the shortcut
// needs a real Mach-O even though its work is only configuration and exec.
#import <Foundation/Foundation.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv) {
  @autoreleasepool {
    NSBundle* bundle = [NSBundle mainBundle];
    NSURL* resourceURL = bundle.resourceURL;
    if (!resourceURL) {
      fprintf(stderr, "PowerPCBridge shortcut: no bundle resources\n");
      return 1;
    }
    NSURL* configURL = [resourceURL URLByAppendingPathComponent:@"Shortcut.plist"];
    NSDictionary* config = [NSDictionary dictionaryWithContentsOfURL:configURL];
    if (![config isKindOfClass:NSDictionary.class]) {
      fprintf(stderr, "PowerPCBridge shortcut: missing Shortcut.plist\n");
      return 1;
    }
    NSString* configuredEngine = [config objectForKey:@"Engine"];
    NSString* sysroot = [config objectForKey:@"Sysroot"];
    NSArray* arguments = [config objectForKey:@"Arguments"];
    if (![configuredEngine isKindOfClass:NSString.class] ||
        ![sysroot isKindOfClass:NSString.class] || ![arguments isKindOfClass:NSArray.class]) {
      fprintf(stderr, "PowerPCBridge shortcut: invalid Shortcut.plist\n");
      return 1;
    }

    NSString* canonicalEngine = @"/Applications/PowerPCBridge.app/Contents/Resources/cocaine";
    NSString* engine = canonicalEngine;
    if (![NSFileManager.defaultManager isExecutableFileAtPath:engine]) engine = configuredEngine;

    setenv("COCAINE_SYSROOT", sysroot.UTF8String, 1);
    setenv("COCAINE_SEAMLESS", "1", 1);
    setenv("COCAINE_HOST_BONJOUR", [[config objectForKey:@"HostBonjour"] boolValue] ? "1" : "0", 1);

    NSUInteger count = arguments.count;
    char** child = calloc(count + 2, sizeof(char*));
    if (!child) return 1;
    child[0] = (char*)engine.fileSystemRepresentation;
    for (NSUInteger i = 0; i < count; i++) {
      id value = [arguments objectAtIndex:i];
      if (![value isKindOfClass:NSString.class]) return 1;
      child[i + 1] = (char*)[(NSString*)value fileSystemRepresentation];
    }
    child[count + 1] = NULL;
    execv(engine.fileSystemRepresentation, child);
    fprintf(stderr, "PowerPCBridge shortcut: cannot start %s: %s\n",
            engine.fileSystemRepresentation, strerror(errno));
    return 1;
  }
}
