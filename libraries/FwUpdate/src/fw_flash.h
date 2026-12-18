// fw_flash.h -- the updater's hardware access, private to this library.
//
// Kept apart from fw_update.cpp so tests/host can run that unmodified against a
// simulated flash.
#pragma once
#include "fw_update.h"
#include <stdint.h>

// We manage the TOP of the app region: the meta/commit page, and the staged
// image right below it, growing downward.
#define FWUP_APP_END 0xED000UL
#define FWUP_META 0xEC000UL
#define FWUP_PAGE 4096UL

// The bytes of flash at `addr`
const void *fwFlashAt(uint32_t addr);

// Where the running image was linked to start, and where it ends. Staging must
// stay above the end.
uint32_t fwFlashAppStart(void);
uint32_t fwFlashUsedEnd(void);

// These run from flash, so never use them on the running image. An erase halts
// the CPU for ~85 ms: callers keep to one per loop() pass, so that the 8 s
// watchdog and the RF link only see brief hiccups.
void fwFlashErasePage(uint32_t page);
void fwFlashWriteWords(uint32_t addr, const uint32_t *w, uint32_t nWords);

// Replace the application with the `size` bytes at `staged`, then reset. The
// caller must have verified them: the old application is erased first.
__attribute__((noreturn)) void fwFlashInstall(uint32_t staged, uint32_t size);

// Erase the application, InternalFS and the bootloader settings, then reset.
__attribute__((noreturn)) void fwFlashWipe(void);
