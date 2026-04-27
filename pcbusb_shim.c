/*
 * PCBUSB shim for macOS — adds the PCAN-Basic API enumeration calls
 * (PCAN_ATTACHED_CHANNELS_COUNT / PCAN_ATTACHED_CHANNELS / PCAN_CHANNEL_CONDITION)
 * that PCBUSB doesn't implement, so Qt 6's QtSerialBus PEAK plugin can
 * discover the PCAN-USB / XCAN-USB adapter natively.
 *
 * Build: clang -dynamiclib -arch arm64 -arch x86_64 -O2 \
 *          -framework IOKit -framework CoreFoundation \
 *          -reexport_library /usr/local/lib/libPCBUSB.0.13.dylib \
 *          -install_name /Library/Frameworks/PCBUSB.framework/Versions/A/PCBUSB \
 *          -compatibility_version 1 -current_version 1 \
 *          -o PCBUSB pcbusb_shim.c
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <dlfcn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

typedef uint16_t TPCANHandle;
typedef uint32_t TPCANStatus;
typedef uint8_t  TPCANParameter;
typedef uint16_t TPCANBaudrate;

#define PCAN_NONEBUS                  0x00U
#define PCAN_USBBUS1                  0x51U
#define PCAN_USBBUS_LAST              (PCAN_USBBUS1 + 15)

#define PCAN_ATTACHED_CHANNELS_COUNT  0x2A
#define PCAN_ATTACHED_CHANNELS        0x2B
#define PCAN_CHANNEL_CONDITION        0x07
#define PCAN_HARDWARE_NAME            0x0E

#define PCAN_BAUD_500K                0x001CU

#define PCAN_ERROR_OK                 0x00000U
#define PCAN_ERROR_ILLPARAMTYPE       0x08000U

#define PCAN_CHANNEL_UNAVAILABLE      0x00U
#define PCAN_CHANNEL_AVAILABLE        0x01U

#define PCAN_USB_DEVICE               0x05U  /* TPCANDevice value for USB */

/* Qt 6's peakcan_symbols_p.h defines TPCANChannelInformation without packing
 * so it ends up 52 bytes with 3 padding bytes after device_name[33]. */
typedef struct {
    TPCANHandle channel_handle;
    uint8_t     device_type;
    uint8_t     controller_number;
    uint32_t    device_features;
    char        device_name[33];
    uint32_t    device_id;
    uint32_t    channel_condition;
} TPCANChannelInformation;
_Static_assert(sizeof(TPCANChannelInformation) == 52,
               "TPCANChannelInformation must be 52 bytes (Qt 6 default alignment)");

/* Resolve real symbol from re-exported libPCBUSB. RTLD_NEXT skips ourselves. */
static TPCANStatus real_CAN_GetValue_call(TPCANHandle ch, TPCANParameter p, void *b, uint32_t n)
{
    static TPCANStatus (*real)(TPCANHandle, TPCANParameter, void*, uint32_t) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "CAN_GetValue");
    return real ? real(ch, p, b, n) : PCAN_ERROR_ILLPARAMTYPE;
}

static TPCANStatus real_CAN_Initialize_call(TPCANHandle ch, TPCANBaudrate br,
                                             uint8_t hw, uint32_t io, uint16_t intr)
{
    static TPCANStatus (*real)(TPCANHandle, TPCANBaudrate, uint8_t, uint32_t, uint16_t) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "CAN_Initialize");
    return real ? real(ch, br, hw, io, intr) : PCAN_ERROR_ILLPARAMTYPE;
}

static TPCANStatus real_CAN_Uninitialize_call(TPCANHandle ch)
{
    static TPCANStatus (*real)(TPCANHandle) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "CAN_Uninitialize");
    return real ? real(ch) : PCAN_ERROR_ILLPARAMTYPE;
}

/* Enumerate USB devices that look like PCAN-USB / XCAN-USB clones.
 * PEAK PCAN-USB classic: vendor 0x0c72, product 0x000c
 * Some clones reuse vendor 0x0c72 too.
 * We additionally look at USB Product Name string for "PCAN" or "XCAN". */
static int enumerate_pcan_usb(char names[16][33])
{
    int found = 0;
    CFMutableDictionaryRef m = IOServiceMatching("IOUSBDevice");
    if (!m) return 0;
    io_iterator_t iter = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, m, &iter) != KERN_SUCCESS)
        return 0;
    io_object_t dev;
    while ((dev = IOIteratorNext(iter)) && found < 16) {
        int vid = 0, pid = 0;
        char prod[64] = {0};
        CFTypeRef v = IORegistryEntryCreateCFProperty(dev, CFSTR("idVendor"), kCFAllocatorDefault, 0);
        CFTypeRef p = IORegistryEntryCreateCFProperty(dev, CFSTR("idProduct"), kCFAllocatorDefault, 0);
        CFTypeRef n = IORegistryEntryCreateCFProperty(dev, CFSTR("USB Product Name"), kCFAllocatorDefault, 0);
        if (v) { CFNumberGetValue(v, kCFNumberIntType, &vid); CFRelease(v); }
        if (p) { CFNumberGetValue(p, kCFNumberIntType, &pid); CFRelease(p); }
        if (n) { CFStringGetCString(n, prod, sizeof prod, kCFStringEncodingUTF8); CFRelease(n); }
        int looks_like_pcan = (vid == 0x0c72) ||
                              strcasestr(prod, "PCAN") || strcasestr(prod, "XCAN");
        if (looks_like_pcan) {
            snprintf(names[found], 33, "%s",
                     prod[0] ? prod : "PCAN-USB");
            found++;
        }
        IOObjectRelease(dev);
    }
    if (iter) IOObjectRelease(iter);
    return found;
}

/* Probe a single USBBUS handle for availability by attempting Initialize. */
static int probe_channel_available(TPCANHandle ch)
{
    TPCANStatus s = real_CAN_Initialize_call(ch, PCAN_BAUD_500K, 0, 0, 0);
    if (s == PCAN_ERROR_OK) {
        real_CAN_Uninitialize_call(ch);
        return 1;
    }
    return 0;
}

/* Public override. Linker reexports everything else from libPCBUSB; this
 * symbol shadows the one in the re-exported lib because it's in the main
 * image and the dyld lookup order resolves the main image first. */
__attribute__((visibility("default")))
TPCANStatus CAN_GetValue(TPCANHandle Channel, TPCANParameter Parameter,
                         void *Buffer, uint32_t BufferLength)
{
    if (Parameter == PCAN_ATTACHED_CHANNELS_COUNT && Channel == PCAN_NONEBUS) {
        if (BufferLength < sizeof(uint32_t)) return PCAN_ERROR_ILLPARAMTYPE;
        char names[16][33];
        int n = enumerate_pcan_usb(names);
        *(uint32_t *)Buffer = (uint32_t)n;
        return PCAN_ERROR_OK;
    }

    if (Parameter == PCAN_ATTACHED_CHANNELS && Channel == PCAN_NONEBUS) {
        char names[16][33];
        int n = enumerate_pcan_usb(names);
        size_t need = (size_t)n * sizeof(TPCANChannelInformation);
        if (BufferLength < need) return PCAN_ERROR_ILLPARAMTYPE;
        TPCANChannelInformation *out = (TPCANChannelInformation *)Buffer;
        for (int i = 0; i < n; i++) {
            memset(&out[i], 0, sizeof out[i]);
            out[i].channel_handle    = (TPCANHandle)(PCAN_USBBUS1 + i);
            out[i].device_type       = PCAN_USB_DEVICE;
            out[i].controller_number = (uint8_t)i;
            out[i].device_features   = 0;
            snprintf(out[i].device_name, sizeof out[i].device_name, "%s", names[i]);
            out[i].device_id         = 0;
            out[i].channel_condition = probe_channel_available((TPCANHandle)(PCAN_USBBUS1 + i))
                                       ? PCAN_CHANNEL_AVAILABLE
                                       : PCAN_CHANNEL_UNAVAILABLE;
        }
        return PCAN_ERROR_OK;
    }

    if (Parameter == PCAN_CHANNEL_CONDITION &&
        Channel >= PCAN_USBBUS1 && Channel <= PCAN_USBBUS_LAST) {
        if (BufferLength < sizeof(uint32_t)) return PCAN_ERROR_ILLPARAMTYPE;
        *(uint32_t *)Buffer = probe_channel_available(Channel)
                              ? PCAN_CHANNEL_AVAILABLE
                              : PCAN_CHANNEL_UNAVAILABLE;
        return PCAN_ERROR_OK;
    }

    if (Parameter == PCAN_HARDWARE_NAME &&
        Channel >= PCAN_USBBUS1 && Channel <= PCAN_USBBUS_LAST) {
        /* Only fill if real call fails. Try real first. */
        TPCANStatus rs = real_CAN_GetValue_call(Channel, Parameter, Buffer, BufferLength);
        if (rs == PCAN_ERROR_OK) return rs;
        char names[16][33]; int n = enumerate_pcan_usb(names);
        int idx = Channel - PCAN_USBBUS1;
        if (idx < n && BufferLength >= 33) {
            snprintf((char *)Buffer, 33, "%s", names[idx]);
            return PCAN_ERROR_OK;
        }
        return rs;
    }

    return real_CAN_GetValue_call(Channel, Parameter, Buffer, BufferLength);
}
