# Makefile - build Jakesoft Checklists on Linux with prc-tools and PilRC.
#
#   make            builds Checklists.prc
#   make clean      removes build output
#
# Needs m68k-palmos-gcc, build-prc (prc-tools 2.3 / prc-tools-remix),
# pilrc, and a Palm OS SDK installed where prc-tools can find it
# (for example /opt/palmdev/sdk-3.5, registered with palmdev-prep).
#
# SDK picks the headers: 3.5 by default; use "make SDK=5r3" if that is the
# only SDK you have.  The app still runs on Palm OS 3.0 either way because
# the code checks the ROM version before using anything newer.

SDK      = 3.5

CC       = m68k-palmos-gcc
PILRC    = pilrc
BUILDPRC = build-prc

CFLAGS   = -palmos$(SDK) -O2 -Wall -Wno-multichar
LDFLAGS  = -palmos$(SDK)

APP      = Checklists
BUILD    = build

all: $(APP).prc

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/checklist.o: Src/checklist.c Src/checklist_res.h | $(BUILD)
	$(CC) $(CFLAGS) -c Src/checklist.c -o $@

$(BUILD)/checklist: $(BUILD)/checklist.o
	$(CC) $(LDFLAGS) $^ -o $@

# PilRC runs inside Rsc so it finds the .bmp files next to the .rcp.
$(BUILD)/checklist.ro: Rsc/checklist.rcp Src/checklist_res.h Rsc/*.bmp | $(BUILD)
	cd Rsc && $(PILRC) -q -ro -I ../Src checklist.rcp ../$@

$(APP).prc: $(APP).def $(BUILD)/checklist $(BUILD)/checklist.ro
	$(BUILDPRC) -o $@ $(APP).def $(BUILD)/checklist $(BUILD)/checklist.ro

clean:
	rm -rf $(BUILD) $(APP).prc

.PHONY: all clean
