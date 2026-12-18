// Fixed flash layout for the RF channel-history journal.
//
// Normal application images are capped immediately below this window, while
// staged WebUSB update data starts above it. Keeping the journal outside both
// regions lets learned RF history survive ordinary firmware updates. A full
// board wipe still erases this application-flash window intentionally.
#pragma once
#include <flash_store.h>
#include <fw_update.h>
#include <stdint.h>

#define RF_CHANNEL_JOURNAL_PAGE_BYTES 4096u
#define RF_CHANNEL_JOURNAL_PAGE_COUNT 2u
#ifndef OPK_RF_JOURNAL_BASE
#define OPK_RF_JOURNAL_BASE 0x86000UL
#endif
#define RF_CHANNEL_JOURNAL_BASE OPK_RF_JOURNAL_BASE
#define RF_CHANNEL_JOURNAL_END     \
	(RF_CHANNEL_JOURNAL_BASE + \
	 RF_CHANNEL_JOURNAL_PAGE_BYTES * RF_CHANNEL_JOURNAL_PAGE_COUNT)

static_assert((RF_CHANNEL_JOURNAL_BASE &
	       (RF_CHANNEL_JOURNAL_PAGE_BYTES - 1u)) == 0u,
	      "RF journal base must be page aligned");
static_assert(RF_CHANNEL_JOURNAL_BASE == FWUP_APP_BASE + FWUP_MAX_IMG,
	      "RF journal does not start where the largest application ends");
static_assert(RF_CHANNEL_JOURNAL_END <= STORE_BACKUP_BASE &&
		      RF_CHANNEL_JOURNAL_END <= FWUP_STAGE_BASE,
	      "RF journal overlaps the file backups or staged firmware");
