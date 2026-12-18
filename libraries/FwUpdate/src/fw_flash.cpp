#include "fw_flash.h"
#include <Arduino.h>

// internal LittleFS sits between the app region and the bootloader; the full-board erase leaves it raw-erased
// (a factory reset only reformats it).
#define FWUP_FS_BASE 0xED000UL
#define FWUP_FS_END 0xF4000UL
#define FWUP_BL_SETTINGS 0xFF000UL

// code/rodata (__etext) plus the .data init image loaded right after it (.data is the last flash-loaded section
// in the core's linker script)
extern "C" {
extern uint32_t __etext[];
extern uint32_t __data_start__[];
extern uint32_t __data_end__[];
extern uint32_t __flash_arduino_start[];
}

uint32_t fwFlashAppStart(void)
{
	return (uint32_t)__flash_arduino_start;
}

uint32_t fwFlashUsedEnd(void)
{
	return (uint32_t)__etext +
	       ((uint32_t)__data_end__ - (uint32_t)__data_start__);
}

const void *fwFlashAt(uint32_t addr)
{
	return (const void *)addr;
}

void fwFlashErasePage(uint32_t page)
{
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
	while (!NRF_NVMC->READY) {
	}
	NRF_NVMC->ERASEPAGE = page;
	while (!NRF_NVMC->READY) {
	}
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
	while (!NRF_NVMC->READY) {
	}
}
void fwFlashWriteWords(uint32_t addr, const uint32_t *w, uint32_t nWords)
{
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
	while (!NRF_NVMC->READY) {
	}
	for (uint32_t i = 0; i < nWords; i++) {
		((volatile uint32_t *)addr)[i] = w[i];
		while (!NRF_NVMC->READY) {
		}
	}
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
	while (!NRF_NVMC->READY) {
	}
}

// ---- boot-time apply ---------------------------------------------------------------------------------------
// Runs entirely from RAM (.data section => copied out of flash by the startup code) with interrupts off: it
// erases and rewrites the very flash the rest of the firmware executes from, so from the first erase to the
// reset it must not touch ANY flash-resident code or data -- only registers, its arguments, and the two
// flash regions it copies between. No calls, no libc, volatile pointers so the compiler can't lift the loops
// into memcpy/memcmp libcalls.
//
// Power-cut safety is in the ordering: all target pages are erased up front (the vector page first), pages
// 1..N-1 are written forward, then the vector page is written BACKWARD so word 0 -- the app-validity marker
// the bootloader checks -- is the final word written anywhere in the app. Interrupt the sequence at any
// point and the board reads as app-less: the UF2 bootloader keeps it, drag-and-drop recovers it.
#define FWUP_RAMFUNC \
	__attribute__((used, noinline, section(".data.opk_ramfunc")))
FWUP_RAMFUNC static void ramApply(uint32_t dst, uint32_t src, uint32_t size,
				  uint32_t metaPage, uint32_t blSettings)
{
	volatile uint32_t *d = (volatile uint32_t *)dst;
	const volatile uint32_t *s = (const volatile uint32_t *)src;
	const uint32_t words = size / 4;
	const uint32_t pg0w = words < FWUP_PAGE / 4 ? words : FWUP_PAGE / 4;

	// 1) erase every target page; dst itself (the vector page) goes first
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
	while (!NRF_NVMC->READY) {
	}
	for (uint32_t a = dst; a < dst + size; a += FWUP_PAGE) {
		NRF_WDT->RR[0] = WDT_RR_RR_Reload;
		NRF_NVMC->ERASEPAGE = a;
		while (!NRF_NVMC->READY) {
		}
	}
	// 2) write pages 1..N-1 forward, then the vector page backward (word 0 dead-last)
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
	while (!NRF_NVMC->READY) {
	}
	for (uint32_t w = FWUP_PAGE / 4; w < words; w++) {
		if ((w & 1023) == 0)
			NRF_WDT->RR[0] = WDT_RR_RR_Reload;
		d[w] = s[w];
		while (!NRF_NVMC->READY) {
		}
	}
	for (uint32_t w = pg0w; w-- > 0;) {
		d[w] = s[w];
		while (!NRF_NVMC->READY) {
		}
	}
	// 3) verify the copy word-for-word against the staged source
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
	while (!NRF_NVMC->READY) {
	}
	uint32_t bad = 0;
	for (uint32_t w = 0; w < words; w++) {
		if ((w & 4095) == 0)
			NRF_WDT->RR[0] = WDT_RR_RR_Reload;
		if (d[w] != s[w]) {
			bad = 1;
			break;
		}
	}
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
	while (!NRF_NVMC->READY) {
	}
	if (bad) {
		// flash cell failure: make the app unambiguously invalid (bootloader keeps the board) instead
		// of resetting into a half-good image. Meta is erased below so this can't loop.
		NRF_NVMC->ERASEPAGE = dst;
		while (!NRF_NVMC->READY) {
		}
	} else {
		// 4) bootloader settings: leave the exact "valid app, CRC check disabled" state drag-and-drop
		// (MSC) flashing leaves. A previous adafruit-nrfutil serial-DFU flash records a real CRC16 here,
		// and the bootloader re-checks it EVERY boot -- stale, it would fail our new image straight into
		// DFU mode. Layout = SDK11 bootloader_settings_t; word 0 ([bank_0=BANK_VALID_APP][bank_0_crc=0])
		// is written last so an interrupted settings write falls back to the erased-settings path.
		NRF_WDT->RR[0] = WDT_RR_RR_Reload;
		NRF_NVMC->ERASEPAGE = blSettings;
		while (!NRF_NVMC->READY) {
		}
		NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
		while (!NRF_NVMC->READY) {
		}
		volatile uint32_t *bs = (volatile uint32_t *)blSettings;
		bs[6] = 0; // sd_image_start
		while (!NRF_NVMC->READY) {
		}

		// app_image_size (bank_0_size is the authoritative one)
		bs[5] = 0;
		while (!NRF_NVMC->READY) {
		}
		bs[4] = 0; // bl_image_size
		while (!NRF_NVMC->READY) {
		}
		bs[3] = 0; // sd_image_size
		while (!NRF_NVMC->READY) {
		}
		bs[2] = size; // bank_0_size
		while (!NRF_NVMC->READY) {
		}
		bs[1] = 0x000000FEUL; // bank_1 = BANK_ERASED
		while (!NRF_NVMC->READY) {
		}

		// bank_0 = BANK_VALID_APP, bank_0_crc = 0 ("not used")
		bs[0] = 0x00000001UL;
		while (!NRF_NVMC->READY) {
		}
		NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
		while (!NRF_NVMC->READY) {
		}
	}
	// 5) disarm: erase the meta page so the (old or new) firmware boots normally from here on
	NRF_NVMC->ERASEPAGE = metaPage;
	while (!NRF_NVMC->READY) {
	}
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
	while (!NRF_NVMC->READY) {
	}
	// 6) reset -- raw AIRCR write; NVIC_SystemReset() is inline but keep even its helpers out of the path
	__asm volatile("dsb 0xF" ::: "memory");
	*(volatile uint32_t *)0xE000ED0CUL = (0x5FAUL << 16) | (1UL << 2);
	for (;;) {
	}
}

void fwFlashInstall(uint32_t staged, uint32_t size)
{
	// Point of no return. Freeze the system: nothing may run from app flash once the copy starts. The WDT
	// is forced on first (it survives soft reset if the previous boot armed it, but not power-on), so even
	// a fault inside the copier resets into the safe app-less/bootloader state instead of hanging forever.
	__disable_irq();
	if (!NRF_WDT->RUNSTATUS) {
		NRF_WDT->CONFIG =
			(WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos) |
			(WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos);
		NRF_WDT->CRV = 8UL * 32768UL - 1; // ~8 s, same as the app's own
		NRF_WDT->RREN = WDT_RREN_RR0_Msk;
		NRF_WDT->TASKS_START = 1;
	}
	NRF_WDT->RR[0] = WDT_RR_RR_Reload;
	// call through a volatile pointer: the compiler must materialize the RAM address and may not inline the
	// copier back into flash-resident code
	void (*volatile apply)(uint32_t, uint32_t, uint32_t, uint32_t,
			       uint32_t) = ramApply;
	apply(FWUP_APP_BASE, staged, size, FWUP_META, FWUP_BL_SETTINGS);
	for (;;) {
	} // unreachable (ramApply resets)
}

// ---- full-board wipe (debug-only "erase everything") -------------------------------------------------------
// Like ramApply, runs entirely from RAM with interrupts off -- it erases the very flash it would otherwise
// execute from, so no calls/libc/flash constants, only registers + arguments + NVMC. It erases the ENTIRE app
// region, the LittleFS config/bond region, and the bootloader settings page; the MBR, SoftDevice, and the
// bootloader itself are left intact so the board still enumerates as the UF2 mass-storage drive. Afterwards no
// valid app exists, so the Adafruit bootloader stays in UF2 mode on EVERY boot until firmware is flashed again.
// Power-cut safe by the same ordering as ramApply: the app vector page is erased FIRST, so the board reads
// app-less from that instant on -- an interrupted wipe still lands in the safe UF2-bootloader state.
FWUP_RAMFUNC static void ramWipe(uint32_t appBase, uint32_t appEnd,
				 uint32_t fsBase, uint32_t fsEnd,
				 uint32_t blSettings)
{
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
	while (!NRF_NVMC->READY) {
	}
	// app vector page first (word 0 = the bootloader's app-validity marker)
	NRF_WDT->RR[0] = WDT_RR_RR_Reload;
	NRF_NVMC->ERASEPAGE = appBase;
	while (!NRF_NVMC->READY) {
	}
	// rest of the app region (code, rodata, .data-init, staged-image scratch, the wipe marker itself)
	for (uint32_t a = appBase + FWUP_PAGE; a < appEnd; a += FWUP_PAGE) {
		NRF_WDT->RR[0] = WDT_RR_RR_Reload;
		NRF_NVMC->ERASEPAGE = a;
		while (!NRF_NVMC->READY) {
		}
	}
	// LittleFS: cfg.bin (settings) + bonds.bin (pairings) -- no user data survives
	for (uint32_t a = fsBase; a < fsEnd; a += FWUP_PAGE) {
		NRF_WDT->RR[0] = WDT_RR_RR_Reload;
		NRF_NVMC->ERASEPAGE = a;
		while (!NRF_NVMC->READY) {
		}
	}
	// bootloader settings: drop any "valid app" record so the boot check relies only on the (now erased)
	// app vector -> UF2 mode every boot.
	NRF_WDT->RR[0] = WDT_RR_RR_Reload;
	NRF_NVMC->ERASEPAGE = blSettings;
	while (!NRF_NVMC->READY) {
	}
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
	while (!NRF_NVMC->READY) {
	}
	// reset -- raw AIRCR write (keep NVIC_SystemReset's helpers out of the now-erased flash)
	__asm volatile("dsb 0xF" ::: "memory");
	*(volatile uint32_t *)0xE000ED0CUL = (0x5FAUL << 16) | (1UL << 2);
	for (;;) {
	}
}

void fwFlashWipe(void)
{
	// Point of no return -- identical freeze discipline to fwFlashInstall: IRQs off, WDT forced on so a
	// fault mid-erase still resets into the safe app-less state. The erase (~200 pages) drops USB the instant
	// it starts; the WDT is reloaded per page so the ~18 s run never trips it.
	__disable_irq();
	if (!NRF_WDT->RUNSTATUS) {
		NRF_WDT->CONFIG =
			(WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos) |
			(WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos);
		NRF_WDT->CRV = 8UL * 32768UL - 1; // ~8 s
		NRF_WDT->RREN = WDT_RREN_RR0_Msk;
		NRF_WDT->TASKS_START = 1;
	}
	NRF_WDT->RR[0] = WDT_RR_RR_Reload;
	void (*volatile wipe)(uint32_t, uint32_t, uint32_t, uint32_t,
			      uint32_t) = ramWipe;
	wipe(FWUP_APP_BASE, FWUP_APP_END, FWUP_FS_BASE, FWUP_FS_END,
	     FWUP_BL_SETTINGS);
	for (;;) {
	} // unreachable (ramWipe resets)
}
