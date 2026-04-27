PCBUSB_VERSION ?= 0.13
PCBUSB_TARBALL := macOS_Library_for_PCANUSB_v$(PCBUSB_VERSION).tar.gz
PCBUSB_URL     := https://github.com/mac-can/PCBUSB-Library/releases/download/v$(PCBUSB_VERSION)/$(PCBUSB_TARBALL)

REAL_LIB        := /usr/local/lib/libPCBUSB.$(PCBUSB_VERSION).dylib
REAL_LIB_LINK   := /usr/local/lib/libPCBUSB.dylib

SHIM_INSTALL_FRAMEWORK := /Library/Frameworks/PCBUSB.framework/Versions/A/PCBUSB
SHIM_INSTALL_DLOPEN    := /opt/homebrew/lib/PCBUSB

CFLAGS := -dynamiclib -arch arm64 -arch x86_64 -O2 \
          -framework IOKit -framework CoreFoundation \
          -Wl,-reexport_library,$(REAL_LIB) \
          -install_name $(SHIM_INSTALL_FRAMEWORK) \
          -compatibility_version 1 -current_version 1

.PHONY: all build pcbusb shim install uninstall verify clean

all: install

# Download + install real libPCBUSB if missing
pcbusb:
	@if [ ! -f "$(REAL_LIB)" ]; then \
	    echo ">>> Downloading libPCBUSB $(PCBUSB_VERSION)"; \
	    tmp=$$(mktemp -d); \
	    curl -fsSL "$(PCBUSB_URL)" -o "$$tmp/$(PCBUSB_TARBALL)"; \
	    tar -xzf "$$tmp/$(PCBUSB_TARBALL)" -C "$$tmp"; \
	    sudo mkdir -p /usr/local/lib /usr/local/include; \
	    sudo cp "$$tmp/PCBUSB/libPCBUSB.$(PCBUSB_VERSION).dylib" "$(REAL_LIB)"; \
	    sudo cp "$$tmp/PCBUSB/PCBUSB.h" /usr/local/include/PCBUSB.h; \
	    sudo chmod 755 "$(REAL_LIB)"; \
	    sudo ln -sf "$(REAL_LIB)" "$(REAL_LIB_LINK)"; \
	    rm -rf "$$tmp"; \
	fi
	@echo ">>> libPCBUSB present at $(REAL_LIB)"

# Build shim
build: pcbusb PCBUSB

PCBUSB: pcbusb_shim.c
	clang $(CFLAGS) -o PCBUSB pcbusb_shim.c
	@# Reexport path was @rpath/...; rewrite to absolute so dyld finds it.
	install_name_tool -change @rpath/libPCBUSB.$(PCBUSB_VERSION).dylib $(REAL_LIB) PCBUSB
	@file PCBUSB

# Install shim into framework dir + dlopen-bare-name path
install: build
	sudo mkdir -p "$$(dirname $(SHIM_INSTALL_FRAMEWORK))" /Library/Frameworks/PCBUSB.framework /opt/homebrew/lib
	sudo install -m 755 PCBUSB $(SHIM_INSTALL_FRAMEWORK)
	sudo ln -sfh A /Library/Frameworks/PCBUSB.framework/Versions/Current
	sudo ln -sfh Versions/Current/PCBUSB /Library/Frameworks/PCBUSB.framework/PCBUSB
	sudo install -m 755 PCBUSB $(SHIM_INSTALL_DLOPEN)
	sudo codesign --force --sign - $(SHIM_INSTALL_FRAMEWORK) $(SHIM_INSTALL_DLOPEN)
	@echo ">>> shim installed at:"
	@echo "      $(SHIM_INSTALL_FRAMEWORK)"
	@echo "      $(SHIM_INSTALL_DLOPEN)"
	@$(MAKE) verify

verify:
	@echo ">>> verifying via dlopen('PCBUSB') + CAN_GetValue(ATTACHED_CHANNELS_COUNT)"
	@python3 -c "import ctypes; \
	             lib = ctypes.CDLL('PCBUSB'); \
	             buf = (ctypes.c_uint8 * 4)(); \
	             r = lib.CAN_GetValue(0, 0x2A, buf, 4); \
	             n = int.from_bytes(bytes(buf), 'little'); \
	             print(f'    status=0x{r:X}  attached_count={n}'); \
	             assert r == 0, 'shim CAN_GetValue intercept FAILED'"

uninstall:
	sudo rm -f $(SHIM_INSTALL_DLOPEN) $(SHIM_INSTALL_FRAMEWORK)
	sudo rm -f /Library/Frameworks/PCBUSB.framework/PCBUSB \
	           /Library/Frameworks/PCBUSB.framework/Versions/Current
	sudo rmdir /Library/Frameworks/PCBUSB.framework/Versions/A 2>/dev/null || true
	sudo rmdir /Library/Frameworks/PCBUSB.framework/Versions   2>/dev/null || true
	sudo rmdir /Library/Frameworks/PCBUSB.framework            2>/dev/null || true
	@echo ">>> shim uninstalled (real libPCBUSB at $(REAL_LIB) left in place)"

clean:
	rm -f PCBUSB
