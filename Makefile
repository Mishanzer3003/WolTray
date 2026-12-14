CC      = x86_64-w64-mingw32-gcc
CFLAGS  = -Wall -Wextra -Os -s -mwindows -municode -static -ffunction-sections -fdata-sections -Wl,--gc-sections

all: WolTray.exe WolTrayManager.exe

WolTray.exe: src/woltray.c
	$(CC) $(CFLAGS) -o $@ $< -lws2_32 -liphlpapi -lshell32 -luser32 -lgdi32 -ladvapi32

WolTrayManager.exe: src/manager.c
	$(CC) $(CFLAGS) -o $@ $< -lshell32 -luser32 -lgdi32 -ladvapi32

clean:
	rm -f *.exe

.PHONY: all clean
