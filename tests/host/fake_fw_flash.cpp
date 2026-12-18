// fake_fw_flash.cpp -- simulated flash under the firmware updater, replacing
// libraries/FwUpdate/src/fw_flash.cpp.
#include "host.h"
#include <fw_flash.h>
#include <algorithm>
#include <climits>
#include <cstring>

host::Bytes host::stagingFlash(FWUP_APP_END - FWUP_STAGE_BASE, 0xFF);
uint32_t host::firmwareEnd = FWUP_APP_BASE;
unsigned host::stagingSteps = UINT_MAX;

static uint8_t *at(uint32_t addr, uint32_t len)
{
	host::check(addr >= FWUP_STAGE_BASE && addr + len <= FWUP_APP_END,
		    "updater stays inside the staging flash", __FILE__,
		    __LINE__);
	return &host::stagingFlash[addr - FWUP_STAGE_BASE];
}

static void step()
{
	if (!host::stagingSteps)
		throw host::PowerCut();
	host::stagingSteps--;
}

const void *fwFlashAt(uint32_t addr)
{
	return at(addr, 4);
}

uint32_t host::appStart = FWUP_APP_BASE;

uint32_t fwFlashAppStart()
{
	return host::appStart;
}

uint32_t fwFlashUsedEnd()
{
	return host::firmwareEnd;
}

void fwFlashErasePage(uint32_t page)
{
	host::check(page % FWUP_PAGE == 0, "erase is page aligned", __FILE__,
		    __LINE__);
	uint8_t *bytes = at(page, FWUP_PAGE);
	step();
	std::fill(bytes, bytes + FWUP_PAGE, 0xFF);
}

void fwFlashWriteWords(uint32_t addr, const uint32_t *w, uint32_t nWords)
{
	for (uint32_t i = 0; i < nWords; i++) {
		uint8_t *bytes = at(addr + i * 4, 4);
		uint32_t old;
		memcpy(&old, bytes, 4);
		host::check(old == UINT32_MAX, "word is erased before writing",
			    __FILE__, __LINE__);
		step();
		memcpy(bytes, &w[i], 4);
	}
}

void fwFlashInstall(uint32_t staged, uint32_t size)
{
	throw host::Install{ staged, size };
}

void fwFlashWipe()
{
	throw host::Wipe();
}
