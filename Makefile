TARGET = ArcaneEndless
OBJS = game.o sprites.o psp_main.o

CFLAGS = -O2 -G0 -Wall -ffast-math
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)

LIBS = -lpspgu -lpsppower -lm
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Arcane Endless

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

# ---- desktop tools (no PSP needed) ----
# make test    -> bot plays the game headless:   ./arcane_test <char 0-5> <stage 0-4> <minutes> <seed> [maxout level]
# make atlas   -> dumps the generated art atlas: ./atlas_dump atlas.ppm
# make render  -> renders a frame to an image:   ./render_test <level> <frames> <stage> out.ppm [spell mask] [char]
test:
	gcc -O2 -Wall -DGAME_TEST game.c sprites.c test_main.c -o arcane_test -lm
atlas:
	gcc -O2 -Wall sprites.c atlas_dump.c -o atlas_dump -lm
render:
	gcc -O2 -Wall -DGAME_TEST game.c sprites.c render_test.c -o render_test -lm
