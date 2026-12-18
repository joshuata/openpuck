#include "host.h"
#include "mode_dinput.h"
#include <flash_store.h>
#include <fw_flash.h>
#include <fw_update.h>
#include <climits>
#include <cstring>

using host::Bytes;

static const uint32_t CHUNK = 128;

static void put32(Bytes &data, size_t offset, uint32_t value)
{
	for (int i = 0; i < 4; i++)
		data[offset + i] = (uint8_t)(value >> (8 * i));
}

// A plausible application: a stack pointer and reset vector, then filler.
static Bytes image(uint32_t size, uint8_t seed = 1)
{
	Bytes img(size);
	for (uint32_t i = 0; i < size; i++)
		img[i] = (uint8_t)(i * 7 + i / 256 + seed);
	put32(img, 0, 0x20040000);
	// Inside the application whichever SoftDevice the board has
	put32(img, 4, 0x27101);
	return img;
}

static uint32_t crcOf(const Bytes &img)
{
	return storeCrc32(img.data(), img.size());
}

static uint8_t begin(const Bytes &img)
{
	return fwupBegin((uint32_t)img.size(), crcOf(img));
}

static void sendChunks(const Bytes &img, uint32_t from, uint32_t to)
{
	for (uint32_t off = from; off < to; off += CHUNK) {
		uint32_t len = to - off < CHUNK ? to - off : CHUNK;
		CHECK_EQ(fwupChunk(off, &img[off], (uint8_t)len), FWUP_OK);
		CHECK_EQ(fwupNextOff(), off + len);
	}
}

static uint8_t stage(const Bytes &img)
{
	CHECK_EQ(begin(img), FWUP_OK);
	sendChunks(img, 0, (uint32_t)img.size());
	return fwupEnd();
}

// What the next boot would install; empty if it would start the old firmware.
static Bytes boot()
{
	try {
		fwupWipeIfArmed();
		fwupApplyIfArmed();
	} catch (const host::Install &install) {
		auto from = host::stagingFlash.begin() +
			    (install.staged - FWUP_STAGE_BASE);
		return Bytes(from, from + install.size);
	}
	return Bytes();
}

TEST(update_installs_exactly_what_was_sent)
{
	for (uint32_t size :
	     { 8u, 4096u, 4100u, 70000u, (uint32_t)FWUP_MAX_IMG }) {
		const Bytes img = image(size);
		CHECK_EQ(stage(img), FWUP_OK);
		CHECK(boot() == img);
	}
}

TEST(update_survives_until_the_install_finishes)
{
	// Power lost during the install: the next boot must be able to repeat it
	const Bytes img = image(5000);
	CHECK_EQ(stage(img), FWUP_OK);
	CHECK(boot() == img);
	CHECK(boot() == img);
}

TEST(update_accepts_the_crc_the_web_panel_computes)
{
	// From zlib.crc32(), which matches crc32() in docs/index.html
	const Bytes img = image(4100);
	CHECK_EQ(fwupBegin(4100, 0x1C85C708), FWUP_OK);
	sendChunks(img, 0, 4100);
	CHECK_EQ(fwupEnd(), FWUP_OK);
}

TEST(update_record_layout_is_unchanged)
{
	// Read at boot by whichever firmware is installed by then
	CHECK_EQ(stage(image(4100)), FWUP_OK);
	auto meta = host::stagingFlash.begin() + (0xEC000 - FWUP_STAGE_BASE);
	Bytes want(20);
	put32(want, 0, 0x32465055);
	put32(want, 4, 4100);
	put32(want, 8, 0x1C85C708);
	put32(want, 12, 0xEA000);
	put32(want, 16, 0xD5459434);
	CHECK(Bytes(meta, meta + 20) == want);
}

TEST(update_with_a_bad_crc_is_refused)
{
	const Bytes img = image(5000);
	CHECK_EQ(fwupBegin(5000, crcOf(img) ^ 1), FWUP_OK);
	sendChunks(img, 0, 5000);
	CHECK_EQ(fwupEnd(), FWUP_ERR_CRC);
	CHECK_EQ(fwupEnd(), FWUP_ERR_STATE);
	CHECK(boot().empty());
}

TEST(update_that_is_not_an_application_is_refused)
{
	struct {
		uint32_t sp, reset;
	} cases[] = {
		{ 0xFFFFFFFF, 0xFFFFFFFF },
		{ 0x20040004, FWUP_APP_BASE + 0x101 },
		{ 0x20000002, FWUP_APP_BASE + 0x101 },
		{ 0x20040000, FWUP_APP_BASE + 0x100 }, // not Thumb
		{ 0x20040000, FWUP_APP_BASE - 1 },
		{ 0x20040000, 0xED001 },
	};
	for (const auto &c : cases) {
		Bytes img = image(5000);
		put32(img, 0, c.sp);
		put32(img, 4, c.reset);
		CHECK_EQ(stage(img), FWUP_ERR_VECTOR);
		CHECK(boot().empty());
	}
	CHECK_EQ(stage(Bytes(4, 0)), FWUP_ERR_VECTOR);
}

TEST(update_of_a_bad_size_is_refused)
{
	for (uint32_t size :
	     { 0u, 4097u, 4098u, (uint32_t)FWUP_MAX_IMG + 4, 0xFFFFFFFCu }) {
		CHECK_EQ(fwupBegin(size, 0), FWUP_ERR_BOUNDS);
		const uint8_t data[4] = {};
		CHECK_EQ(fwupChunk(0, data, 4), FWUP_ERR_STATE);
	}
}

TEST(update_never_stages_over_the_running_firmware)
{
	const Bytes img = image(FWUP_MAX_IMG);

	// One erased page must separate the two
	host::firmwareEnd = FWUP_STAGE_BASE - 4096;
	CHECK_EQ(begin(img), FWUP_OK);
	host::firmwareEnd += 4;
	CHECK_EQ(begin(img), FWUP_ERR_BOUNDS);
	CHECK_EQ(stage(image(FWUP_MAX_IMG - 4096)), FWUP_OK);
}

TEST(update_refuses_a_build_linked_elsewhere)
{
	host::appStart = FWUP_APP_BASE + 4096;
	CHECK_EQ(begin(image(1024)), FWUP_ERR_BOUNDS);
}

TEST(update_chunks_must_arrive_in_order)
{
	const Bytes img = image(1024);
	CHECK_EQ(begin(img), FWUP_OK);
	sendChunks(img, 0, 256);
	CHECK_EQ(fwupChunk(384, &img[384], 128), FWUP_ERR_OFFSET);
	// Overlaps both old and new data
	CHECK_EQ(fwupChunk(192, &img[192], 128), FWUP_ERR_OFFSET);
	CHECK_EQ(fwupNextOff(), 256);

	// The panel resends a chunk whose acknowledgement was lost. Writing the
	// same words again would fail the test.
	CHECK_EQ(fwupChunk(128, &img[128], 128), FWUP_OK);
	CHECK_EQ(fwupNextOff(), 256);

	sendChunks(img, 256, 1024);
	CHECK_EQ(fwupEnd(), FWUP_OK);
	CHECK(boot() == img);
}

TEST(update_chunks_of_a_bad_length_are_refused)
{
	const Bytes img = image(256);
	CHECK_EQ(begin(img), FWUP_OK);
	for (int len : { 0, 2, 127, 132, 252 })
		CHECK_EQ(fwupChunk(0, img.data(), (uint8_t)len),
			 FWUP_ERR_BOUNDS);
	sendChunks(img, 0, 252);
	CHECK_EQ(fwupChunk(252, img.data(), 8), FWUP_ERR_BOUNDS);

	// The end offset wraps round to a small one
	CHECK_EQ(fwupChunk(0xFFFFFFFC, img.data(), 8), FWUP_ERR_OFFSET);
	CHECK_EQ(fwupNextOff(), 252);
}

TEST(update_commands_out_of_sequence_are_refused)
{
	const Bytes img = image(1024);
	CHECK_EQ(fwupChunk(0, img.data(), 128), FWUP_ERR_STATE);
	CHECK_EQ(fwupEnd(), FWUP_ERR_STATE);

	CHECK_EQ(begin(img), FWUP_OK);
	sendChunks(img, 0, 512);
	CHECK_EQ(fwupEnd(), FWUP_ERR_STATE);
	CHECK(boot().empty());

	// An early END does not end the transfer
	sendChunks(img, 512, 1024);
	CHECK_EQ(fwupEnd(), FWUP_OK);

	// The panel repeats END if its acknowledgement was lost
	CHECK_EQ(fwupEnd(), FWUP_OK);
	CHECK(boot() == img);
}

TEST(aborting_an_update_disarms_it)
{
	const Bytes img = image(1024);
	CHECK_EQ(begin(img), FWUP_OK);
	sendChunks(img, 0, 512);
	fwupAbort();
	CHECK_EQ(fwupChunk(512, &img[512], 128), FWUP_ERR_STATE);
	CHECK_EQ(fwupEnd(), FWUP_ERR_STATE);
	CHECK(boot().empty());

	CHECK_EQ(stage(img), FWUP_OK);
	fwupAbort();
	CHECK_EQ(fwupEnd(), FWUP_ERR_STATE);
	CHECK(boot().empty());
}

TEST(starting_an_update_disarms_the_previous_one)
{
	const Bytes img = image(1024);
	CHECK_EQ(stage(img), FWUP_OK);
	CHECK_EQ(begin(img), FWUP_OK);
	CHECK(boot().empty());

	// Even if the new one is refused
	CHECK_EQ(stage(img), FWUP_OK);
	CHECK_EQ(fwupBegin(0, 0), FWUP_ERR_BOUNDS);
	CHECK(boot().empty());
}

TEST(update_interrupted_anywhere_installs_nothing_partial)
{
	// Same size, so that the second overwrites the first in place
	const Bytes first = image(4100, 1), second = image(4100, 2);
	CHECK_EQ(stage(first), FWUP_OK);
	const Bytes armed = host::stagingFlash;

	bool finished = false;
	for (unsigned steps = 0; !finished; steps++) {
		host::stagingFlash = armed;
		host::stagingSteps = steps;
		try {
			CHECK_EQ(stage(second), FWUP_OK);
			finished = true;
		} catch (const host::PowerCut &) {
		}
		host::stagingSteps = UINT_MAX;
		if (finished)
			CHECK(boot() == second);
		else if (steps == 0)
			CHECK(boot() == first);
		else
			CHECK(boot().empty());
	}
}

TEST(damaged_update_is_discarded_at_boot)
{
	CHECK_EQ(stage(image(5000)), FWUP_OK);
	const Bytes armed = host::stagingFlash;
	const size_t meta = FWUP_META - FWUP_STAGE_BASE;
	const size_t staged = meta - 8192;

	for (size_t at : { staged, staged + 4999, meta + 4, meta + 8, meta + 12,
			   meta + 16 }) {
		host::stagingFlash = armed;
		host::stagingFlash[at] ^= 1;
		CHECK(boot().empty());
		CHECK_EQ(host::stagingFlash[meta], 0xFF);
	}
}

TEST(update_record_pointing_outside_the_staging_flash_is_discarded)
{
	struct {
		uint32_t size, staged;
	} cases[] = {
		{ 4096, FWUP_APP_BASE },
		{ 4096, 0x85000 },
		{ 4100, 0xEB000 },
		{ 4096, 0xEA004 },
		{ FWUP_MAX_IMG + 4, FWUP_STAGE_BASE },
		{ 4098, 0xEA000 },
		{ 0, 0xEB000 },
	};
	for (const auto &c : cases) {
		uint32_t meta[5] = { 0x32465055, c.size, 0, c.staged, 0 };
		fwFlashErasePage(FWUP_META);

		// Make everything else about the update valid, so that only the
		// bounds checks can catch it
		if (c.staged >= FWUP_STAGE_BASE && c.size) {
			const Bytes img = image(c.size);
			uint8_t *to =
				&host::stagingFlash[c.staged - FWUP_STAGE_BASE];
			memcpy(to, img.data(), c.size);

			// Two of them run into the record itself
			memset(&host::stagingFlash[FWUP_META - FWUP_STAGE_BASE],
			       0xFF, 4096);
			fwFlashWriteWords(FWUP_META, meta, 1);
			meta[2] = storeCrc32(to, c.size);
			fwFlashErasePage(FWUP_META);
		}
		meta[4] = storeCrc32(meta, 16);
		fwFlashWriteWords(FWUP_META, meta, 5);
		CHECK(boot().empty());
	}
}

static bool bootWipes()
{
	try {
		fwupWipeIfArmed();
	} catch (const host::Wipe &) {
		return true;
	}
	return false;
}

TEST(full_wipe_happens_only_when_armed)
{
	CHECK(!bootWipes());
	CHECK_EQ(stage(image(1024)), FWUP_OK);
	CHECK(!bootWipes());

	fwupArmFullWipe();
	fwupApplyIfArmed();
	CHECK(bootWipes());

	// Starting an update cancels it
	CHECK_EQ(begin(image(1024)), FWUP_OK);
	CHECK(!bootWipes());
}

static void append32(Bytes &data, uint32_t value)
{
	data.resize(data.size() + 4);
	put32(data, data.size() - 4, value);
}

static void checkAck(uint8_t status, uint32_t nextOff)
{
	host::run(2);
	Bytes want = { 0xAB, 5, status };
	append32(want, nextOff);
	CHECK(host::panelRead() == want);
}

TEST(webusb_panel_updates_the_firmware)
{
	host::boot(g_dinputCtl, MODE_DINPUT);
	host::panelConnected = true;
	host::run(1);
	host::panelRead();

	const Bytes img = image(40000);
	Bytes command = { 0x20 };
	append32(command, (uint32_t)img.size());
	append32(command, crcOf(img));
	host::panelSend(command);
	checkAck(FWUP_OK, 0);

	for (uint32_t off = 0; off < img.size(); off += CHUNK) {
		uint32_t len = (uint32_t)img.size() - off;
		if (len > CHUNK)
			len = CHUNK;
		command = { 0x21 };
		append32(command, off);
		command.push_back((uint8_t)len);
		command.insert(command.end(), &img[off], &img[off] + len);
		host::panelSend(command);
		checkAck(FWUP_OK, off + len);
	}

	// Checking the image must not look like a stuck main loop
	const unsigned beats = host::loopBeats;
	host::panelSend({ 0x22 });
	checkAck(FWUP_OK, (uint32_t)img.size());
	CHECK_EQ(host::loopBeats - beats, 3);

	host::expectReset = true;
	bool reset = false;
	host::panelSend({ 0x23 });
	try {
		host::run(2);
	} catch (const host::Reset &) {
		reset = true;
	}
	CHECK(reset);
	CHECK(boot() == img);
}
