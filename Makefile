# Testador de controles e memory card do PS2 — Retrogames
#   make          -> testador_ps2.elf (PCSX2, OPL, wLaunchELF, FMCB)
#   make limpa    -> apaga o build
# Requer PS2SDK e GSKIT no ambiente (~/.bashrc já exporta).
EE_BIN = testador_ps2.elf
.DEFAULT_GOAL := all

IRX_NOMES := sio2man padman mcman mcserv
IRX_OBJS  := $(addprefix build/irx_,$(addsuffix .o,$(IRX_NOMES)))

EE_OBJS  = build/main.o $(IRX_OBJS)
EE_INCS += -I$(GSKIT)/include -I$(PS2SDK)/ee/include -I$(PS2SDK)/common/include
EE_LDFLAGS += -L$(GSKIT)/lib
# libpadx = protocolo do XPADMAN, o mesmo do padman.irx do PS2SDK (pressão e vibração)
EE_LIBS += -lgskit -ldmakit -ldma -lpadx -lmc -lpatches -ldebug -lm

all: $(EE_BIN)

build/main.o: main.c
	@mkdir -p build
	$(EE_CC) -D_EE -G0 -O2 -Wall $(EE_INCS) -c $< -o $@

build/irx_%.c: $(PS2SDK)/iop/irx/%.irx
	@mkdir -p build
	$(PS2SDK)/bin/bin2c $< $@ $*_irx

build/irx_%.o: build/irx_%.c
	$(EE_CC) -D_EE -G0 -O2 -c $< -o $@

.PRECIOUS: build/irx_%.c

limpa:
	rm -rf build $(EE_BIN)

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
