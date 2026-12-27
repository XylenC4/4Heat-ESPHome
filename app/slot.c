#include <string.h>
#include "slot.h"
#include "nvm.h"

#define SR_MAGIC 0x31544C53u
#define REC(i) ((const slotrec_t *)(SLOTREC_BASE + (i) * 256u))

static int rec_ok(const slotrec_t *r)
{
	return r->magic == SR_MAGIC && r->active < 2 && r->check == crc32((const uint8_t *)r, sizeof(*r) - 4u);
}

static int newest(void)         /* row of the current record, or -1 */
{
	int a = rec_ok(REC(0)), b = rec_ok(REC(1));
	if (a && b) return (int32_t)(REC(1)->seq - REC(0)->seq) > 0;
	return a ? 0 : b ? 1 : -1;
}

void slot_load(slotrec_t *r)
{
	int i = newest();
	if (i >= 0) memcpy(r, REC(i), sizeof(*r));
	else memset(r, 0, sizeof(*r));
}

void slot_save(slotrec_t *r)
{
	int i = newest();
	r->magic = SR_MAGIC;
	r->seq++;
	r->check = crc32((const uint8_t *)r, sizeof(*r) - 4u);
	nvm_program((uint32_t)(uintptr_t)REC(i == 0), (const uint8_t *)r, sizeof(*r));
}
