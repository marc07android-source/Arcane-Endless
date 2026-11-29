TARGET = ArcaneEndless
OBJS = src/game.o src/psp_main.o

CFLAGS = -O2 -G0 -Wall -Wdouble-promotion -fsingle-precision-constant -ffunction-sections -fdata-sections
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)
LDFLAGS = -Wl,--gc-sections
LIBS = -lpspgu -lm

BUILD_PRX = 1
PSP_LARGE_MEMORY = 0
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Arcane Endless

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
