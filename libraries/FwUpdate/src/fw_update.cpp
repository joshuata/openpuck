// Staged firmware update: WebUSB streams the new app image into unused upper app-region flash; a verified
// meta-page commit arms it; the next boot applies it from RAM. See fw_update.h for the protocol and the
// corruption-safety invariant every step here preserves.
#include "fw_update.h"
#include "fw_flash.h"
#include <flash_store.h>
#include <string.h>

static_assert(FWUP_STAGE_BASE ==
		      ((FWUP_META - FWUP_MAX_IMG) & ~(FWUP_PAGE - 1)),
	      "staging would start somewhere else");

// Also what keeps the install from overlapping its own source
static_assert(STORE_BACKUP_BASE >= FWUP_APP_BASE + FWUP_MAX_IMG &&
		      STORE_BACKUP_END <= FWUP_STAGE_BASE,
	      "file backups overlap the application or staged firmware");

// Capability tag, searched for BY THE PANEL inside any .uf2 it is about to flash: an image without this
// exact string predates panel updates, so flashing it silently locks future updates back to UF2-DFU
// drag-and-drop -- the panel warns before letting that happen. Bump the suffix only on a breaking protocol
// change (the panel searches for this exact value). The asm reference below keeps it through --gc-sections.
static const char FWUP_TAG[] = "OPK-FWUP-v1";

#define FWUP_META_MAGIC 0x32465055UL // "UPF2"
// Full-board-wipe arm marker, written to the meta page instead of a FwupMeta. Distinct magic + its bitwise
// complement in the next word so neither an erased page (0xFFFFFFFF) nor a stray FwupMeta can spoof the arm.
#define FWUP_WIPE_MAGIC 0x57495045UL // "WIPE"
struct FwupMeta {
	uint32_t magic, size, crc, staged;
	uint32_t metaCrc; // CRC32 over the four fields above
};
static_assert(sizeof(FwupMeta) == 20, "FwupMeta layout");

// CRC a flash range, beating between blocks: a full-size image takes long enough
// for OpenPuck's wedge reporter (>300 ms stall) to push an unsolicited status
// blob into the IN pipe just as the panel waits for the 0x22 ack.
static uint32_t crc32Flash(uint32_t addr, uint32_t len)
{
	uint32_t crc = 0;
	while (len) {
		uint32_t blk = len > 16384 ? 16384 : len;
		crc = storeCrc32(fwFlashAt(addr), blk, crc);
		addr += blk;
		len -= blk;
		fwupBeat();
	}
	return crc;
}

// staged image must start with a plausible Cortex-M vector table: initial SP word-aligned in RAM (256 KiB on
// the nRF52840), reset vector Thumb within the app region. Last line of defense against arming a non-app blob.
static bool vectorsPlausible(uint32_t imgAddr, uint32_t size)
{
	if (size < 8)
		return false;
	const uint32_t *vectors = (const uint32_t *)fwFlashAt(imgAddr);
	uint32_t sp = vectors[0];
	uint32_t rv = vectors[1];
	return sp >= 0x20000000UL && sp <= 0x20040000UL && (sp & 3) == 0 &&
	       (rv & 1) && rv >= FWUP_APP_BASE && rv < FWUP_APP_END;
}

// ---- staging state (transfer is strictly sequential; every ack carries s_off so the panel can resync) -----
static bool s_active = false;
static uint32_t s_size, s_crc, s_base, s_off, s_erased;

uint32_t fwupNextOff(void)
{
	return s_off;
}

uint8_t fwupBegin(uint32_t size, uint32_t crc32)
{
	s_active = false;
	// any BEGIN first disarms a previously staged update -- a restarted transfer must never leave a stale
	// commit behind (the staged bytes it points at are about to be overwritten).
	fwFlashErasePage(FWUP_META);
	if (size == 0 || size > FWUP_MAX_IMG || (size & 3))
		return FWUP_ERR_BOUNDS;
	// This build installs to FWUP_APP_BASE
	if (fwFlashAppStart() != FWUP_APP_BASE)
		return FWUP_ERR_BOUNDS;
	uint32_t base = (FWUP_META - size) & ~(FWUP_PAGE - 1);
	// keep a page of slack above the running image so staging can NEVER touch live code/rodata/.data-init
	if (base < fwFlashUsedEnd() + FWUP_PAGE)
		return FWUP_ERR_BOUNDS;
	s_size = size;
	s_crc = crc32;
	s_base = base;
	s_off = 0;

	// pages erased lazily, one per chunk at most (85 ms CPU stall each)
	s_erased = base;
	s_active = true;
	return FWUP_OK;
}

uint8_t fwupChunk(uint32_t off, const uint8_t *d, uint8_t len)
{
	if (!s_active)
		return FWUP_ERR_STATE;
	if (len == 0 || len > 128 || (len & 3) || off + len > s_size)
		return FWUP_ERR_BOUNDS;
	if (off != s_off) {
		// duplicate of already-written data (panel retried a chunk whose ack got lost): don't rewrite
		// the words (nRF52 flash allows only 2 writes per word between erases) -- just re-ack.
		if (off < s_off && off + len <= s_off)
			return FWUP_OK;

		// gap/desync: ack carries s_off, panel resends from there
		return FWUP_ERR_OFFSET;
	}
	while (s_erased < s_base + off + len) {
		fwFlashErasePage(s_erased);
		s_erased += FWUP_PAGE;
	}

	// chunk arrives unaligned in the command buffer; NVMC wants word writes
	uint32_t w[32];
	memcpy(w, d, len);
	fwFlashWriteWords(s_base + off, w, len / 4);
	s_off = off + len;
	return FWUP_OK;
}

uint8_t fwupEnd(void)
{
	if (!s_active) {
		// duplicate END (the panel retried because our ack got lost): if the commit it is asking about
		// is exactly the one already on the meta page, re-report success instead of ERR_STATE.
		const FwupMeta *m = (const FwupMeta *)fwFlashAt(FWUP_META);
		if (s_size && m->magic == FWUP_META_MAGIC &&
		    m->size == s_size && m->crc == s_crc)
			return FWUP_OK;
		return FWUP_ERR_STATE;
	}
	if (s_off != s_size)
		return FWUP_ERR_STATE;
	s_active = false;
	// verify what actually landed in flash, not what we were sent
	if (crc32Flash(s_base, s_size) != s_crc)
		return FWUP_ERR_CRC;
	if (!vectorsPlausible(s_base, s_size))
		return FWUP_ERR_VECTOR;
	// COMMIT: this meta page write is the single arming action of the whole protocol
	FwupMeta m = { FWUP_META_MAGIC, s_size, s_crc, s_base, 0 };
	m.metaCrc = storeCrc32(&m, 16);
	fwFlashErasePage(FWUP_META);
	fwFlashWriteWords(FWUP_META, (const uint32_t *)&m, 5);
	return FWUP_OK;
}

void fwupAbort(void)
{
	s_active = false;
	fwFlashErasePage(FWUP_META);
}

// Arm a full-board wipe: erase the meta page and stamp the wipe marker (self-complementary pair). Runs at
// RUNTIME on the meta page only -- the same NVMC path fwupBegin()/fwupChunk() already use during a live
// transfer, never the app region we execute from. Any staged update is dropped (its bytes are about to be
// erased anyway). The caller reboots; fwupWipeIfArmed() does the erase from RAM at the next boot.
void fwupArmFullWipe(void)
{
	s_active = false;
	uint32_t w[2] = { FWUP_WIPE_MAGIC, (uint32_t)~FWUP_WIPE_MAGIC };
	fwFlashErasePage(FWUP_META);
	fwFlashWriteWords(FWUP_META, w, 2);
}

void fwupApplyIfArmed(void)
{
	// materialize a reference to the capability tag so the linker's --gc-sections keeps it in the image
	__asm volatile("" ::"r"(FWUP_TAG));
	const FwupMeta *m = (const FwupMeta *)fwFlashAt(FWUP_META);

	// erased page (0xFFFFFFFF) = nothing armed: the common path, zero boot cost
	if (m->magic != FWUP_META_MAGIC)
		return;
	// snapshot, then validate EVERYTHING before touching any flash; anything off -> disarm and boot normally
	FwupMeta v = { m->magic, m->size, m->crc, m->staged, m->metaCrc };
	bool ok = v.metaCrc == storeCrc32(&v, 16);
	ok = ok && v.size && v.size <= FWUP_MAX_IMG && (v.size & 3) == 0;
	ok = ok && v.staged >= FWUP_APP_BASE + FWUP_MAX_IMG &&
	     v.staged + v.size <= FWUP_META &&
	     (v.staged & (FWUP_PAGE - 1)) == 0;
	ok = ok && crc32Flash(v.staged, v.size) ==
			   v.crc; // staged bytes still intact?
	ok = ok && vectorsPlausible(v.staged, v.size);
	if (!ok) {
		fwFlashErasePage(FWUP_META);
		return;
	}
	fwFlashInstall(v.staged, v.size);
}

void fwupWipeIfArmed(void)
{
	const uint32_t *m = (const uint32_t *)fwFlashAt(FWUP_META);

	// not armed (the common path): erased page or a FwupMeta -> nothing to do
	if (m[0] != FWUP_WIPE_MAGIC || m[1] != (uint32_t)~FWUP_WIPE_MAGIC)
		return;
	fwFlashWipe();
}
