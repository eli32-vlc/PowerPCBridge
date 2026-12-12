#include "viewer/seamless.h"

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "viewer/clipboard.h"

extern char** environ;

namespace {
const char kWindowProbeScript[] =
#include "windowprobe_guest.inc"
;

bool seamless_env_enabled() {
  const char* value = getenv("COCAINE_SEAMLESS");
  return value && strcmp(value, "0") != 0;
}

pid_t start_window_probe(const std::string& self, const std::string& sysroot,
                         const std::string& session, pid_t root, int* output, int* input) {
  const std::string python = sysroot + "/usr/bin/python2.5";
  if (access(python.c_str(), X_OK) != 0) {
    fprintf(stderr, "cocaine: seamless windows need Leopard's Python 2.5 at %s\n", python.c_str());
    return -1;
  }
  int outfds[2] = {-1, -1};
  int infds[2] = {-1, -1};
  if (pipe(outfds) != 0 || pipe(infds) != 0) {
    fprintf(stderr, "cocaine: seamless window probe pipe: %s\n", strerror(errno));
    return -1;
  }
  std::vector<std::string> args = {self, "--sysroot", sysroot, "--arch", "ppc",
                                   "--env", "PYTHONDONTWRITEBYTECODE=1"};
  if (!session.empty()) {
    args.push_back("--session");
    args.push_back(session);
  }
  args.insert(args.end(), {"--", python, "-c", kWindowProbeScript, std::to_string(root)});
  std::vector<char*> argv;
  for (std::string& arg : args) argv.push_back(arg.data());
  argv.push_back(nullptr);

  std::vector<std::string> env;
  for (char** value = environ; *value; value++) {
    if (strncmp(*value, "COCAINE_ACCESSIBILITY_BROKER=", 29) != 0) env.push_back(*value);
  }
  env.push_back("COCAINE_ACCESSIBILITY_BROKER=1");
  std::vector<char*> envp;
  for (std::string& value : env) envp.push_back(value.data());
  envp.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, outfds[1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, infds[0], STDIN_FILENO);
  posix_spawn_file_actions_addclose(&actions, outfds[0]);
  posix_spawn_file_actions_addclose(&actions, infds[1]);
  pid_t child = -1;
  const int error = posix_spawn(&child, self.c_str(), &actions, nullptr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&actions);
  close(outfds[1]);
  close(infds[0]);
  if (error != 0) {
    fprintf(stderr, "cocaine: cannot start seamless window probe: %s\n", strerror(error));
    close(outfds[0]);
    close(infds[1]);
    return -1;
  }
  *output = outfds[0];
  *input = infds[1];
  return child;
}

std::string guest_application_command(pid_t root) {
  if (root <= 0) return {};
  const std::string command = "ps -o command= -p " + std::to_string(root) + " 2>/dev/null";
  FILE* pipe = popen(command.c_str(), "r");
  if (!pipe) return {};
  char bytes[8192];
  std::string line;
  while (fgets(bytes, sizeof bytes, pipe)) line += bytes;
  pclose(pipe);
  return line;
}

size_t guest_application_marker(const std::string& line) {
  size_t marker = line.rfind(".app/Contents/MacOS/");
  if (marker != std::string::npos) return marker;
  marker = line.rfind(".app");
  if (marker == std::string::npos) return marker;
  const size_t after = marker + 4;
  if (after < line.size() && line[after] != ' ' && line[after] != '\n' && line[after] != '/')
    return std::string::npos;
  return marker;
}

std::string guest_application_name(pid_t root) {
  const std::string line = guest_application_command(root);
  const size_t marker = guest_application_marker(line);
  if (marker == std::string::npos) return {};
  const size_t slash = line.rfind('/', marker);
  if (slash == std::string::npos || slash + 1 >= marker) return {};
  return line.substr(slash + 1, marker - slash - 1);
}

std::string guest_application_bundle(pid_t root, const std::string& sysroot) {
  const std::string line = guest_application_command(root);
  const size_t marker = guest_application_marker(line);
  if (marker == std::string::npos) return {};
  size_t begin = std::string::npos;
  const std::string prefix = sysroot + "/";
  const size_t in_sysroot = line.rfind(prefix, marker);
  if (in_sysroot != std::string::npos && in_sysroot < marker) {
    begin = in_sysroot;
  } else {
    const size_t separator = line.rfind(" -- ", marker);
    if (separator != std::string::npos) {
      begin = line.find_first_not_of(" \t", separator + 4);
    }
  }
  if (begin == std::string::npos || begin >= marker) return {};
  return line.substr(begin, marker + 4 - begin);
}

void adopt_guest_application_icon(pid_t root, const std::string& sysroot) {
  const std::string bundle = guest_application_bundle(root, sysroot);
  if (bundle.empty()) return;
  @autoreleasepool {
    NSString* bundlePath = @(bundle.c_str());
    NSString* plistPath = [bundlePath stringByAppendingPathComponent:@"Contents/Info.plist"];
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:plistPath];
    NSString* icon = [info objectForKey:@"CFBundleIconFile"];
    if (![icon isKindOfClass:NSString.class] || !icon.length) return;
    if (![icon.pathExtension isEqualToString:@"icns"]) icon = [icon stringByAppendingPathExtension:@"icns"];
    NSString* iconPath = [[bundlePath stringByAppendingPathComponent:@"Contents/Resources"]
                          stringByAppendingPathComponent:icon];
    NSImage* image = [[NSImage alloc] initWithContentsOfFile:iconPath];
    if (image.valid) NSApp.applicationIconImage = image;
  }
}

NSDictionary* decode_probe_state(NSString* line, NSString* prefix) {
  if (![line hasPrefix:prefix] || line.length < 2) return nil;
  NSData* data = [[NSData alloc] initWithBase64EncodedString:[line substringFromIndex:1]
                                                     options:NSDataBase64DecodingIgnoreUnknownCharacters];
  if (!data) return nil;
  id plist = [NSPropertyListSerialization propertyListWithData:data
                                                       options:NSPropertyListImmutable
                                                        format:nil error:nil];
  return [plist isKindOfClass:NSDictionary.class] ? plist : nil;
}

CGFloat number(id value, CGFloat fallback) {
  return [value isKindOfClass:NSNumber.class] ? (CGFloat)[value doubleValue] : fallback;
}

NSInteger integer(id value, NSInteger fallback) {
  return [value isKindOfClass:NSNumber.class] ? [value integerValue] : fallback;
}

NSData* inflate_zlib(NSData* compressed, NSUInteger expectedLength) {
  if (!compressed.length || !expectedLength) return nil;
  NSMutableData* result = [NSMutableData dataWithLength:expectedLength];
  if (!result) return nil;
  z_stream stream = {};
  stream.next_in = (Bytef*)compressed.bytes;
  stream.avail_in = (uInt)compressed.length;
  stream.next_out = (Bytef*)result.mutableBytes;
  stream.avail_out = (uInt)result.length;
  if (inflateInit(&stream) != Z_OK) return nil;
  const int status = inflate(&stream, Z_FINISH);
  const bool valid = status == Z_STREAM_END && stream.total_out == expectedLength;
  inflateEnd(&stream);
  return valid ? result : nil;
}
}  // namespace

bool seamless_viewer_enabled() { return seamless_env_enabled(); }

@interface CocaineSeamlessWindow : NSWindow
@end

@implementation CocaineSeamlessWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

@interface CocaineSeamlessView : NSView {
 @public
  const uint8_t* pixels;
  const DisplayFileHeader* header;
  size_t pixelCapacity;
  int guestX, guestY, guestW, guestH;
  CALayer* picture;
  uint32_t shownFrame;
  BOOL hasImage, force, captureChanged;
  NSData* capture;
  NSUInteger captureWidth, captureHeight;
  double scrollX, scrollY;
  double moveX, moveY;
  BOOL titleDrag;
  NSPoint downScreen, downWindowOrigin;
  double downGuestX, downGuestY;
}
- (BOOL)show;
- (void)send:(uint32_t)kind event:(NSEvent*)event;
- (void)send:(uint32_t)kind event:(NSEvent*)event x:(double)x y:(double)y;
@end

@implementation CocaineSeamlessView
- (instancetype)initWithFrame:(NSRect)frame {
  self = [super initWithFrame:frame];
  if (!self) return nil;
  self.wantsLayer = YES;
  self.layer = [CALayer layer];
  self.layer.masksToBounds = YES;
  picture = [CALayer layer];
  picture.frame = self.bounds;
  [self.layer addSublayer:picture];
  return self;
}

- (void)layout {
  [super layout];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  picture.frame = self.bounds;
  picture.contentsScale = self.window.backingScaleFactor ?: 1;
  [CATransaction commit];
}

- (BOOL)show {
  if (!pixels || !header || guestW <= 0 || guestH <= 0) return false;
  const uint32_t before = __atomic_load_n(&header->frame, __ATOMIC_ACQUIRE);
  if (before & 1) return false;
  if (hasImage && !force && !captureChanged && shownFrame == before) return true;
  // After the guest reports a move or resize, wait for the compositor's next
  // complete frame. Copying the new rectangle immediately can capture the
  // desktop that has not yet been covered by the moved window.
  if (hasImage && force && !captureChanged && shownFrame == before) return true;
  const uint32_t width = __atomic_load_n(&header->width, __ATOMIC_RELAXED);
  const uint32_t height = __atomic_load_n(&header->height, __ATOMIC_RELAXED);
  if (!width || !height || (uint64_t)width * height * 4 > pixelCapacity) return false;
  if (guestX < 0 || guestY < 0 || guestX + guestW > (int)width || guestY + guestH > (int)height)
    return false;
  const size_t rowBytes = (size_t)guestW * 4;
  NSMutableData* copy = [NSMutableData dataWithLength:rowBytes * guestH];
  if (!copy) return false;
  uint8_t* out = (uint8_t*)copy.mutableBytes;
  const bool useCapture = capture.length == rowBytes * guestH &&
                          captureWidth == (NSUInteger)guestW && captureHeight == (NSUInteger)guestH;
  const uint8_t* shape = useCapture ? (const uint8_t*)capture.bytes : nullptr;
  for (int row = 0; row < guestH; ++row) {
    const uint8_t* source = pixels + ((size_t)(guestY + row) * width + guestX) * 4;
    uint8_t* target = out + (size_t)row * rowBytes;
    memcpy(target, source, rowBytes);
    if (!useCapture) continue;
    const uint8_t* shapeRow = shape + (size_t)row * rowBytes;
    for (int column = 0; column < guestW; ++column) {
      uint8_t* pixel = target + (size_t)column * 4;
      const uint8_t* captured = shapeRow + (size_t)column * 4;
      // Interior pixels come from the live framebuffer. Edge pixels keep the
      // window server's captured premultiplied color, because the framebuffer
      // has already blended them with the Leopard desktop behind the window.
      if (captured[0] == 255) {
        pixel[0] = 255;
      } else {
        memcpy(pixel, captured, 4);
      }
    }
  }
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  if (__atomic_load_n(&header->frame, __ATOMIC_RELAXED) != before) return false;
  CFDataRef data = (CFDataRef)CFBridgingRetain(copy);
  CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  const CGBitmapInfo bitmapInfo =
      (CGBitmapInfo)(useCapture ? kCGImageAlphaPremultipliedFirst : kCGImageAlphaNoneSkipFirst) |
      (header->big_endian ? kCGBitmapByteOrder32Big : kCGBitmapByteOrder32Little);
  CGImageRef image = CGImageCreate(guestW, guestH, 8, 32, rowBytes, space, bitmapInfo,
                                   provider, NULL, false, kCGRenderingIntentDefault);
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  picture.contents = (__bridge id)image;
  [CATransaction commit];
  CGImageRelease(image);
  CGColorSpaceRelease(space);
  CGDataProviderRelease(provider);
  CFRelease(data);
  shownFrame = before;
  hasImage = YES;
  force = NO;
  captureChanged = NO;
  return true;
}

- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { return YES; }

- (void)send:(uint32_t)kind event:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  if (self.bounds.size.width <= 0 || self.bounds.size.height <= 0) return;
  const double x = guestX + std::clamp(p.x, 0.0, self.bounds.size.width - 1);
  const double y = guestY + std::clamp(self.bounds.size.height - p.y, 0.0, self.bounds.size.height - 1);
  [self send:kind event:event x:x y:y];
}

- (void)send:(uint32_t)kind event:(NSEvent*)event x:(double)x y:(double)y {
  int32_t key = 0, extra = 0, more = 0;
  if (kind >= 10 && kind <= 12) {
    key = event.keyCode;
    extra = (int32_t)(event.modifierFlags & 0xFFFF0000u);
    if (kind != 12) {
      if (event.charactersIgnoringModifiers.length)
        extra |= [event.charactersIgnoringModifiers characterAtIndex:0] & 0xFFFF;
      more = event.isARepeat;
    }
  } else if (kind >= 1 && kind <= 4) {
    more = (int32_t)event.clickCount;
  } else if (kind >= 5 && kind <= 7) {
    moveX += event.deltaX;
    moveY += event.deltaY;
    key = (int32_t)moveX;
    extra = (int32_t)moveY;
    moveX -= key;
    moveY -= extra;
    more = 1;
  } else if (kind == 22) {
    const BOOL fine = event.hasPreciseScrollingDeltas;
    scrollY += fine ? event.scrollingDeltaY / 10 : event.scrollingDeltaY;
    scrollX += fine ? event.scrollingDeltaX / 10 : event.scrollingDeltaX;
    key = (int32_t)scrollY;
    more = (int32_t)scrollX;
    if (!key && !more) return;
    scrollY -= key;
    scrollX -= more;
  }
  const int32_t record[6] = {(int32_t)kind, (int32_t)x, (int32_t)y, key, extra, more};
  send_viewer_input(record);
}

- (void)keyDown:(NSEvent*)event { [self send:10 event:event]; }
- (void)keyUp:(NSEvent*)event { [self send:11 event:event]; }
- (void)flagsChanged:(NSEvent*)event { [self send:12 event:event]; }
- (void)mouseDown:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  downScreen = NSEvent.mouseLocation;
  downWindowOrigin = self.window.frame.origin;
  downGuestX = guestX + p.x;
  downGuestY = guestY + self.bounds.size.height - p.y;
  // Leopard's standard draggable title area is the top strip of the guest
  // window. Moving the host mirror with the same delta keeps the pointer
  // inside it, so the drag events sent to the guest do not clamp at its edge.
  titleDrag = downGuestY >= guestY && downGuestY < guestY + 24;
  [self send:1 event:event];
}
- (void)mouseUp:(NSEvent*)event {
  titleDrag = NO;
  [self send:2 event:event];
}
- (void)rightMouseDown:(NSEvent*)event { [self send:3 event:event]; }
- (void)rightMouseUp:(NSEvent*)event { [self send:4 event:event]; }
- (void)mouseMoved:(NSEvent*)event { [self send:5 event:event]; }
- (void)mouseDragged:(NSEvent*)event {
  if (!titleDrag) {
    [self send:6 event:event];
    return;
  }
  const NSPoint screen = NSEvent.mouseLocation;
  const double dx = screen.x - downScreen.x;
  const double dy = screen.y - downScreen.y;
  [self.window setFrameOrigin:NSMakePoint(downWindowOrigin.x + dx, downWindowOrigin.y + dy)];
  [self send:6 event:event x:downGuestX + dx y:downGuestY - dy];
}
- (void)rightMouseDragged:(NSEvent*)event { [self send:7 event:event]; }
- (void)scrollWheel:(NSEvent*)event { [self send:22 event:event]; }
@end

@interface CocaineSeamlessController : NSObject {
 @public
  const uint8_t* pixels;
  const DisplayFileHeader* header;
  size_t pixelCapacity;
  pid_t writer;
  NSMutableDictionary<NSNumber*, CocaineSeamlessWindow*>* windows;
  NSMutableDictionary<NSNumber*, CocaineSeamlessView*>* views;
  NSMutableDictionary<NSNumber*, NSData*>* captures;
  int output;
  int input;
  pid_t probe;
  NSString* applicationTitle;
  BOOL terminating;
}
- (void)update:(NSDictionary*)state;
- (void)updateMenus:(NSDictionary*)state;
- (void)updateCapture:(NSDictionary*)state;
- (void)pressMenuItem:(NSMenuItem*)sender;
- (void)quit:(id)sender;
- (void)stopProbe;
@end

@implementation CocaineSeamlessController

- (instancetype)init {
  self = [super init];
  if (!self) return nil;
  windows = [NSMutableDictionary dictionary];
  views = [NSMutableDictionary dictionary];
  captures = [NSMutableDictionary dictionary];
  output = -1;
  input = -1;
  probe = -1;
  applicationTitle = nil;
  return self;
}

- (BOOL)systemWindow:(NSDictionary*)info {
  NSString* title = [info[@"title"] isKindOfClass:NSString.class] ? info[@"title"] : @"";
  if ([title isEqualToString:@"Desktop"] || [title isEqualToString:@"Backstop Menubar"] ||
      [title isEqualToString:@"Shared Menubar"])
    return YES;
  const NSInteger level = integer(info[@"level"], 0);
  // loginwindow's wallpaper and window-server desktop coverings live just
  // above or below the desktop key's very negative level.
  if (level < -1000000000) return YES;
  // Menu-server strips belong to the window server rather than the guest
  // application. Match their geometry too, so a localized or renamed strip
  // cannot appear as a second menu bar on the host desktop.
  const CGFloat width = header ? (CGFloat)header->width : 0;
  const CGFloat x = number(info[@"x"], 0);
  const CGFloat y = number(info[@"y"], 0);
  const CGFloat w = number(info[@"w"], 0);
  const CGFloat h = number(info[@"h"], 0);
  const BOOL systemOwned = integer(info[@"owner"], 0) == 0 || integer(info[@"pid"], 0) == 0;
  return systemOwned && width > 0 && x <= 1 && y <= 32 && h <= 32 && w >= width * 0.75;
}

- (NSRect)hostFrame:(NSDictionary*)info {
  NSScreen* screen = NSScreen.mainScreen;
  const NSRect room = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1280, 800);
  const CGFloat x = number(info[@"x"], 0);
  const CGFloat y = number(info[@"y"], 0);
  const CGFloat w = std::max((CGFloat)1, number(info[@"w"], 1));
  const CGFloat h = std::max((CGFloat)1, number(info[@"h"], 1));
  return NSMakeRect(NSMinX(room) + x, NSMaxY(room) - y - h, w, h);
}


- (void)addMenuItems:(NSArray*)items toMenu:(NSMenu*)menu {
  menu.autoenablesItems = NO;
  for (id entry in items) {
    if (![entry isKindOfClass:NSDictionary.class]) continue;
    NSDictionary* info = entry;
    NSString* title = [info[@"title"] isKindOfClass:NSString.class] ? info[@"title"] : @"";
    if ([info[@"separator"] isKindOfClass:NSNumber.class] && [info[@"separator"] boolValue]) {
      [menu addItem:NSMenuItem.separatorItem];
      continue;
    }
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:@selector(pressMenuItem:) keyEquivalent:@""];
    item.target = self;
    item.enabled = ![info[@"enabled"] isKindOfClass:NSNumber.class] || [info[@"enabled"] boolValue];
    item.representedObject = [info[@"path"] isKindOfClass:NSString.class] ? info[@"path"] : @"";
    if ([info[@"marked"] isKindOfClass:NSNumber.class] && [info[@"marked"] boolValue]) item.state = NSControlStateValueOn;
    NSString* key = [info[@"key"] isKindOfClass:NSString.class] ? info[@"key"] : @"";
    if (key.length) {
      item.keyEquivalent = key.lowercaseString;
      NSUInteger mask = 0;
      const NSInteger modifiers = integer(info[@"modifiers"], 0);
      if (modifiers & 0x0100) mask |= NSEventModifierFlagCommand;
      if (modifiers & 0x0200) mask |= NSEventModifierFlagShift;
      if (modifiers & 0x0800) mask |= NSEventModifierFlagOption;
      if (modifiers & 0x1000) mask |= NSEventModifierFlagControl;
      item.keyEquivalentModifierMask = mask;
    }
    NSArray* children = [info[@"items"] isKindOfClass:NSArray.class] ? info[@"items"] : @[];
    if (children.count) {
      NSMenu* submenu = [[NSMenu alloc] initWithTitle:title];
      [self addMenuItems:children toMenu:submenu];
      item.submenu = submenu;
      item.action = nil;
    }
    [menu addItem:item];
  }
}

- (void)updateMenus:(NSDictionary*)state {
  NSArray* guest = [state[@"menus"] isKindOfClass:NSArray.class] ? state[@"menus"] : @[];
  if (!guest.count) return;
  NSMenu* main = [[NSMenu alloc] init];
  NSString* applicationName = nil;
  for (NSUInteger index = 0; index < guest.count; index++) {
    id entry = guest[index];
    if (![entry isKindOfClass:NSDictionary.class]) continue;
    // Leopard's Apple menu operates on the guest system. macOS already owns
    // the host Apple menu, so the first guest menu is not mirrored.
    if (index == 0) continue;
    NSDictionary* info = entry;
    NSString* title = [info[@"title"] isKindOfClass:NSString.class] ? info[@"title"] : @"";
    if (index == 1 && applicationTitle.length) title = applicationTitle;
    if (!title.length) continue;
    if (!applicationName) applicationName = title;
    NSMenu* submenu = [[NSMenu alloc] initWithTitle:title];
    [self addMenuItems:([info[@"items"] isKindOfClass:NSArray.class] ? info[@"items"] : @[])
                toMenu:submenu];
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
    item.submenu = submenu;
    [main addItem:item];
  }
  if (!main.itemArray.count) return;
  if (applicationName) {
    NSProcessInfo.processInfo.processName = applicationName;
    id info = NSBundle.mainBundle.infoDictionary;
    if ([info respondsToSelector:@selector(setObject:forKey:)])
      [(NSMutableDictionary*)info setObject:applicationName forKey:@"CFBundleName"];
  }
  NSApp.mainMenu = main;
  if (applicationName && main.itemArray.count) [main.itemArray[0] setTitle:applicationName];
}

- (void)pressMenuItem:(NSMenuItem*)sender {
  NSString* path = [sender.representedObject isKindOfClass:NSString.class] ? sender.representedObject : nil;
  if (!path.length || input < 0) return;
  const std::string command = std::string("P") + path.UTF8String + "\n";
  const ssize_t written = write(input, command.data(), command.size());
  (void)written;
}

- (void)updateCapture:(NSDictionary*)state {
  NSNumber* wid = @(integer(state[@"id"], 0));
  const NSInteger width = integer(state[@"w"], 0);
  const NSInteger height = integer(state[@"h"], 0);
  NSString* encoded = [state[@"pixels"] isKindOfClass:NSString.class] ? state[@"pixels"] : nil;
  if (!wid.integerValue || width <= 0 || height <= 0 || !encoded.length) return;
  NSData* compressed = [[NSData alloc] initWithBase64EncodedString:encoded
                                                           options:NSDataBase64DecodingIgnoreUnknownCharacters];
  const NSUInteger expected = (NSUInteger)width * (NSUInteger)height * 4;
  NSData* captured = inflate_zlib(compressed, expected);
  if (!captured) return;
  captures[wid] = captured;
  CocaineSeamlessView* view = views[wid];
  if (view && view->guestW == width && view->guestH == height) {
    view->capture = captured;
    view->captureWidth = (NSUInteger)width;
    view->captureHeight = (NSUInteger)height;
    view->captureChanged = YES;
  }
}

- (void)update:(NSDictionary*)state {
  NSArray* list = [state[@"windows"] isKindOfClass:NSArray.class] ? state[@"windows"] : @[];
  NSMutableArray<NSDictionary*>* wanted = [NSMutableArray array];
  for (id entry in list) {
    if ([entry isKindOfClass:NSDictionary.class] && ![self systemWindow:entry]) [wanted addObject:entry];
  }
  NSMutableSet<NSNumber*>* live = [NSMutableSet set];
  for (NSDictionary* info in wanted) {
    NSNumber* wid = @(integer(info[@"id"], 0));
    if (!wid.integerValue) continue;
    [live addObject:wid];
    CocaineSeamlessWindow* window = windows[wid];
    CocaineSeamlessView* view = views[wid];
    const CGFloat w = std::max((CGFloat)1, number(info[@"w"], 1));
    const CGFloat h = std::max((CGFloat)1, number(info[@"h"], 1));
    if (!window) {
      window = [[CocaineSeamlessWindow alloc]
          initWithContentRect:NSMakeRect(0, 0, w, h)
                    styleMask:NSWindowStyleMaskBorderless
                      backing:NSBackingStoreBuffered
                        defer:NO];
      window.releasedWhenClosed = NO;
      window.opaque = NO;
      window.backgroundColor = NSColor.clearColor;
      window.hasShadow = YES;
      window.acceptsMouseMovedEvents = YES;
      NSString* title = [info[@"title"] isKindOfClass:NSString.class] ? info[@"title"] : @"Leopard window";
      window.title = title.length ? title : @"Leopard window";
      view = [[CocaineSeamlessView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
      view->pixels = pixels;
      view->header = header;
      view->pixelCapacity = pixelCapacity;
      NSData* captured = captures[wid];
      if (captured) {
        view->capture = captured;
        view->captureWidth = (NSUInteger)llround(w);
        view->captureHeight = (NSUInteger)llround(h);
        view->captureChanged = YES;
      }
      window.contentView = view;
      windows[wid] = window;
      views[wid] = view;
      [window makeFirstResponder:view];
    }
    const int nextX = (int)llround(number(info[@"x"], 0));
    const int nextY = (int)llround(number(info[@"y"], 0));
    const int nextW = (int)llround(w);
    const int nextH = (int)llround(h);
    if (view->guestX != nextX || view->guestY != nextY || view->guestW != nextW || view->guestH != nextH)
      view->force = YES;
    view->guestX = nextX;
    view->guestY = nextY;
    view->guestW = nextW;
    view->guestH = nextH;
    if (view->capture && (view->captureWidth != (NSUInteger)nextW || view->captureHeight != (NSUInteger)nextH)) {
      view->capture = nil;
      view->captureWidth = view->captureHeight = 0;
    } else if (!view->capture) {
      NSData* captured = captures[wid];
      if (captured.length == (NSUInteger)nextW * (NSUInteger)nextH * 4) {
        view->capture = captured;
        view->captureWidth = (NSUInteger)nextW;
        view->captureHeight = (NSUInteger)nextH;
        view->captureChanged = YES;
      }
    }
    NSString* title = [info[@"title"] isKindOfClass:NSString.class] ? info[@"title"] : @"Leopard window";
    window.title = title.length ? title : @"Leopard window";
    window.alphaValue = std::clamp(number(info[@"alpha"], 1), (CGFloat)0, (CGFloat)1);
    const NSInteger level = integer(info[@"level"], 0);
    window.level = NSNormalWindowLevel + std::max<NSInteger>(0, std::min<NSInteger>(level, 20));
    [window setFrame:[self hostFrame:info] display:NO];
    [view show];
  }
  for (NSNumber* wid in windows.allKeys) {
    if ([live containsObject:wid]) continue;
    CocaineSeamlessWindow* window = windows[wid];
    [windows removeObjectForKey:wid];
    [views removeObjectForKey:wid];
    [captures removeObjectForKey:wid];
    [window close];
  }
  // The guest list is top-to-bottom. Re-apply only that relative order;
  // host windows belonging to other applications stay outside the group.
  CocaineSeamlessWindow* above = nil;
  for (NSDictionary* info in wanted) {
    NSNumber* wid = @(integer(info[@"id"], 0));
    CocaineSeamlessWindow* window = windows[wid];
    if (!window) continue;
    if (!above) {
      [window orderFront:nil];
    } else {
      [window orderWindow:NSWindowBelow relativeTo:above.windowNumber];
    }
    above = window;
  }
}

- (void)tick {
  for (NSNumber* wid in windows) {
    CocaineSeamlessView* view = views[wid];
    [view show];
  }
  if (writer > 0 && kill(writer, 0) != 0) [self quit:nil];
}

- (void)stopProbe {
  if (probe > 0) {
    kill(probe, SIGKILL);
    int status;
    while (waitpid(probe, &status, 0) < 0 && errno == EINTR) {}
    probe = -1;
  }
  if (output >= 0) {
    close(output);
    output = -1;
  }
  if (input >= 0) {
    close(input);
    input = -1;
  }
}

- (void)quit:(id)sender {
  if (terminating) return;
  terminating = YES;
  const int32_t closed[6] = {0, 0, 0, 0, 0, 0};
  (void)write(STDOUT_FILENO, closed, sizeof closed);
  [self stopProbe];
  stop_clipboard_bridge();
  [NSApp terminate:nil];
}
@end

int run_seamless_viewer(const uint8_t* map, size_t size, const DisplayFileHeader* head,
                        const std::string& session, const std::string& self,
                        const std::string& sysroot) {
  @autoreleasepool {
    int session_root = 0;
    if (sscanf(session.c_str(), "cocaine.session.%d.", &session_root) != 1) session_root = 0;
    const std::string application = guest_application_name(session_root);
    if (!application.empty()) NSProcessInfo.processInfo.processName = @(application.c_str());

    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    adopt_guest_application_icon(session_root, sysroot);

    CocaineSeamlessController* controller = [[CocaineSeamlessController alloc] init];
    controller->pixels = map + sizeof *head;
    controller->header = head;
    controller->pixelCapacity = size - sizeof *head;
    controller->writer = (pid_t)head->writer;

    int output = -1;
    int input = -1;
    if (!application.empty()) controller->applicationTitle = @(application.c_str());
    controller->probe = start_window_probe(self, sysroot, session, session_root, &output, &input);
    controller->output = output;
    controller->input = input;
    if (controller->probe < 0) fprintf(stderr, "cocaine: seamless windows are unavailable\n");
    if (output >= 0) {
      [NSThread detachNewThreadWithBlock:^{
        NSMutableData* pending = [NSMutableData data];
        char bytes[4096];
        for (;;) {
          const ssize_t count = read(output, bytes, sizeof bytes);
          if (count <= 0) break;
          [pending appendBytes:bytes length:(NSUInteger)count];
          for (;;) {
            const void* raw = pending.bytes;
            const void* newline = memchr(raw, '\n', pending.length);
            if (!newline) break;
            const NSUInteger length = (const uint8_t*)newline - (const uint8_t*)raw;
            NSString* line = [[NSString alloc] initWithBytes:raw length:length encoding:NSASCIIStringEncoding];
            [pending replaceBytesInRange:NSMakeRange(0, length + 1) withBytes:NULL length:0];
            if (!line) continue;
            dispatch_async(dispatch_get_main_queue(), ^{
              NSDictionary* windows = decode_probe_state(line, @"W");
              if (windows) [controller update:windows];
              NSDictionary* menus = decode_probe_state(line, @"M");
              if (menus) [controller updateMenus:menus];
              NSDictionary* capture = decode_probe_state(line, @"C");
              if (capture) [controller updateCapture:capture];
            });
          }
        }
      }];
    }

    start_clipboard_bridge(self, sysroot, session, head->big_endian != 0);
    signal(SIGPIPE, SIG_IGN);
    NSTimer* timer = [NSTimer timerWithTimeInterval:1.0 / 60 target:controller selector:@selector(tick) userInfo:nil repeats:YES];
    [[NSRunLoop currentRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
    [[NSNotificationCenter defaultCenter] addObserverForName:NSApplicationWillTerminateNotification
                                                      object:NSApp queue:nil
                                                  usingBlock:^(NSNotification* note) {
                                                    [controller stopProbe];
                                                  }];
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp run];
  }
  return 0;
}
