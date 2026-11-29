TARGET = ArcaneEndless
OBJS = game.o psp_main.o

CFLAGS = -O2 -G0 -Wall -ffast-math
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)

LIBS = -lpspgu -lpsppower -lm
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Arcane Endless

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

# ---- desktop sanity build (no PSP needed): make test && ./arcane_test 0 0 30 1 ----
test:
	gcc -O2 -Wall -DGAME_TEST game.c test_main.c -o arcane_test -lm
