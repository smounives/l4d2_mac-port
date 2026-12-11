#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ApplicationServices/ApplicationServices.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    int found;
    uint32_t wid;
    double x;
    double y;
    double w;
    double h;
} WinRect;

static WinRect find_window_for_pid(pid_t target_pid) {
    WinRect best = {0, 0, 0, 0, 0, 0};
    double best_area = -1.0;

    CFArrayRef list = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
        kCGNullWindowID);
    if (!list) {
        list = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
    }
    if (!list) return best;

    CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count; i++) {
        CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(list, i);
        CFNumberRef pid_ref = (CFNumberRef)CFDictionaryGetValue(dict, kCGWindowOwnerPID);
        if (!pid_ref) continue;
        pid_t owner_pid = 0;
        CFNumberGetValue(pid_ref, kCFNumberIntType, &owner_pid);
        if (owner_pid != target_pid) continue;

        CFNumberRef layer_ref = (CFNumberRef)CFDictionaryGetValue(dict, kCGWindowLayer);
        int layer = 0;
        if (layer_ref) CFNumberGetValue(layer_ref, kCFNumberIntType, &layer);
        if (layer != 0) continue;

        CFDictionaryRef bounds_ref = (CFDictionaryRef)CFDictionaryGetValue(dict, kCGWindowBounds);
        CGRect rect = CGRectZero;
        if (!bounds_ref || !CGRectMakeWithDictionaryRepresentation(bounds_ref, &rect)) continue;
        if (rect.size.width < 50.0 || rect.size.height < 50.0) continue;

        double area = rect.size.width * rect.size.height;
        if (area > best_area) {
            best_area = area;
            CFNumberRef wid_ref = (CFNumberRef)CFDictionaryGetValue(dict, kCGWindowNumber);
            uint32_t wid = 0;
            if (wid_ref) CFNumberGetValue(wid_ref, kCFNumberSInt32Type, &wid);
            best.found = 1;
            best.wid = wid;
            best.x = rect.origin.x;
            best.y = rect.origin.y;
            best.w = rect.size.width;
            best.h = rect.size.height;
        }
    }
    CFRelease(list);
    return best;
}

static void activate_pid(pid_t pid) {
    NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (app) {
        [app activateWithOptions:(NSApplicationActivateAllWindows | NSApplicationActivateIgnoringOtherApps)];
        usleep(200000);
    }
}

static int lookup_keycode(const char *name, int *out_shift) {
    *out_shift = 0;
    if (!name || !*name) return -1;

    if (strncmp(name, "0x", 2) == 0 || strncmp(name, "0X", 2) == 0) {
        return (int)strtol(name, NULL, 16);
    }

    static const struct {
        const char *name;
        int code;
        int shift;
    } kTable[] = {
        {"a", 0x00, 0}, {"s", 0x01, 0}, {"d", 0x02, 0}, {"f", 0x03, 0},
        {"h", 0x04, 0}, {"g", 0x05, 0}, {"z", 0x06, 0}, {"x", 0x07, 0},
        {"c", 0x08, 0}, {"v", 0x09, 0}, {"b", 0x0B, 0}, {"q", 0x0C, 0},
        {"w", 0x0D, 0}, {"e", 0x0E, 0}, {"r", 0x0F, 0}, {"y", 0x10, 0},
        {"t", 0x11, 0}, {"1", 0x12, 0}, {"2", 0x13, 0}, {"3", 0x14, 0},
        {"4", 0x15, 0}, {"6", 0x16, 0}, {"5", 0x17, 0}, {"=", 0x18, 0},
        {"9", 0x19, 0}, {"7", 0x1A, 0}, {"-", 0x1B, 0}, {"8", 0x1C, 0},
        {"0", 0x1D, 0}, {"]", 0x1E, 0}, {"o", 0x1F, 0}, {"u", 0x20, 0},
        {"[", 0x21, 0}, {"i", 0x22, 0}, {"p", 0x23, 0}, {"return", 0x24, 0},
        {"enter", 0x24, 0}, {"l", 0x25, 0}, {"j", 0x26, 0}, {"'", 0x27, 0},
        {"k", 0x28, 0}, {";", 0x29, 0}, {"\\", 0x2A, 0}, {",", 0x2B, 0},
        {"/", 0x2C, 0}, {"n", 0x2D, 0}, {"m", 0x2E, 0}, {".", 0x2F, 0},
        {"tab", 0x30, 0}, {"space", 0x31, 0}, {" ", 0x31, 0}, {"grave", 0x32, 0},
        {"tilde", 0x32, 0}, {"`", 0x32, 0}, {"~", 0x32, 1}, {"_", 0x1B, 1},
        {"+", 0x18, 1}, {":", 0x29, 1}, {"\"", 0x27, 1}, {"backspace", 0x33, 0},
        {"esc", 0x35, 0}, {"escape", 0x35, 0},
        {"f1", 0x7A, 0}, {"f2", 0x78, 0}, {"f3", 0x63, 0}, {"f4", 0x76, 0},
        {"f5", 0x60, 0}, {"f6", 0x61, 0}, {"f7", 0x62, 0}, {"f8", 0x64, 0},
        {"f9", 0x65, 0}, {"f10", 0x6D, 0}, {"f11", 0x67, 0}, {"f12", 0x6F, 0},
        {"left", 0x7B, 0}, {"right", 0x7C, 0}, {"down", 0x7D, 0}, {"up", 0x7E, 0},
    };

    char low[64];
    size_t len = strlen(name);
    if (len < sizeof(low)) {
        for (size_t i = 0; i <= len; i++) {
            low[i] = (char)tolower((unsigned char)name[i]);
        }
        for (size_t i = 0; i < sizeof(kTable) / sizeof(kTable[0]); i++) {
            if (strcmp(low, kTable[i].name) == 0) {
                *out_shift = kTable[i].shift;
                return kTable[i].code;
            }
        }
    }
    return -1;
}

static void post_key(pid_t pid, CGKeyCode code, int shift) {
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGEventRef down = CGEventCreateKeyboardEvent(src, code, true);
    CGEventRef up = CGEventCreateKeyboardEvent(src, code, false);
    if (shift) {
        CGEventSetFlags(down, kCGEventFlagMaskShift);
        CGEventSetFlags(up, kCGEventFlagMaskShift);
    }
    CGEventPost(kCGHIDEventTap, down);
    usleep(35000);
    CGEventPost(kCGHIDEventTap, up);
    usleep(25000);
    if (down) CFRelease(down);
    if (up) CFRelease(up);
    if (src) CFRelease(src);
    (void)pid;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 3) {
            fprintf(stderr, "Usage: %s <activate|wininfo|key|type|click> <pid> [args...]\n", argv[0]);
            return 2;
        }
        const char *cmd = argv[1];
        pid_t pid = (pid_t)atoi(argv[2]);

        if (strcmp(cmd, "activate") == 0) {
            activate_pid(pid);
            return 0;
        }
        if (strcmp(cmd, "wininfo") == 0) {
            WinRect r = find_window_for_pid(pid);
            if (!r.found) {
                fprintf(stderr, "NO_WINDOW\n");
                return 1;
            }
            printf("%u %.0f %.0f %.0f %.0f\n", r.wid, r.x, r.y, r.w, r.h);
            return 0;
        }
        if (strcmp(cmd, "key") == 0 && argc >= 4) {
            int shift = 0;
            int kc = lookup_keycode(argv[3], &shift);
            if (kc < 0) {
                fprintf(stderr, "Unknown key: %s\n", argv[3]);
                return 2;
            }
            activate_pid(pid);
            post_key(pid, (CGKeyCode)kc, shift);
            return 0;
        }
        if (strcmp(cmd, "type") == 0 && argc >= 4) {
            activate_pid(pid);
            const char *txt = argv[3];
            for (const char *p = txt; *p; p++) {
                if (*p == '\n') {
                    post_key(pid, 0x24, 0);
                    continue;
                }
                if (p[0] == '\\' && p[1] == 'n') {
                    post_key(pid, 0x24, 0);
                    p++;
                    continue;
                }
                char buf[2] = {*p, '\0'};
                int shift = (*p >= 'A' && *p <= 'Z') ? 1 : 0;
                int kc_shift = 0;
                int kc = lookup_keycode(buf, &kc_shift);
                if (kc >= 0) {
                    post_key(pid, (CGKeyCode)kc, shift || kc_shift);
                }
            }
            return 0;
        }
        if (strcmp(cmd, "click") == 0 && argc >= 5) {
            double xn = atof(argv[3]);
            double yn = atof(argv[4]);
            activate_pid(pid);
            WinRect r = find_window_for_pid(pid);
            if (!r.found) {
                fprintf(stderr, "NO_WINDOW\n");
                return 1;
            }
            CGPoint pt = CGPointMake(r.x + xn * r.w, r.y + yn * r.h);
            CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
            CGEventRef move = CGEventCreateMouseEvent(src, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
            CGEventRef down = CGEventCreateMouseEvent(src, kCGEventLeftMouseDown, pt, kCGMouseButtonLeft);
            CGEventRef up = CGEventCreateMouseEvent(src, kCGEventLeftMouseUp, pt, kCGMouseButtonLeft);
            CGEventPost(kCGHIDEventTap, move);
            usleep(40000);
            CGEventPost(kCGHIDEventTap, down);
            usleep(40000);
            CGEventPost(kCGHIDEventTap, up);
            if (move) CFRelease(move);
            if (down) CFRelease(down);
            if (up) CFRelease(up);
            if (src) CFRelease(src);
            printf("CLICKED %.1f %.1f (win %.0fx%.0f+%.0f+%.0f)\n", pt.x, pt.y, r.w, r.h, r.x, r.y);
            return 0;
        }
        fprintf(stderr, "Invalid arguments\n");
        return 2;
    }
}
