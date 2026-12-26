/* Meanings of known stove datapoint IDs: Home Assistant names, units, state texts.
   Datapoints are still discovered at runtime (stove_link.c); this table only
   labels the IDs it knows. Unknown IDs keep their raw name ("J30015") and are
   published disabled by default. IDs differ between controller boards, so an
   entry only takes effect if the stove actually answers that ID. */
#ifndef DPINFO_H
#define DPINFO_H
#include <stdint.h>

enum {
	DPK_SENSOR,     /* number with unit */
	DPK_TEXT,       /* code -> text (read-only) */
	DPK_SELECT,     /* code -> text, writable when the stove answers it as a B parameter */
	DPK_NUMBER      /* writable B parameter with a range */
};
#define DPF_DISABLED  0x01   /* published, but disabled by default in Home Assistant */
#define DPF_DIAG      0x02   /* "Diagnostic" section */
#define DPF_CONFIG    0x04   /* "Configuration" section */
#define DPF_TEMP      0x08   /* device_class temperature */
#define DPF_PRESSURE  0x10   /* device_class pressure */
#define DPF_CENTI     0x20   /* raw value is 1/100 of the unit */
#define DPF_DECI      0x40   /* raw value is 1/10 of the unit */
#define DPF_BITS      0x80   /* DPK_SENSOR of 8 on/off bits: opts = their 8 names,
                                min = bits enabled by default in Home Assistant */

typedef struct { uint16_t code; const char *text; } dpopt_t;

typedef struct {
	uint16_t id;
	uint8_t  kind, flags;
	const char *oid, *name, *unit, *icon;
	const dpopt_t *opts;       /* DPK_TEXT/SELECT: code -> text pairs; DPF_BITS: bit -> name */
	uint8_t  nopts;
	int16_t  min, max;         /* range of a setting in raw units, 0,0 = unknown */
} dpinfo_t;

/* Entry for a datapoint key (DP_KEY). The controller board decides which table
   is used (stove_link_board()). */
const dpinfo_t *dpinfo_find(uint32_t key);
/* text for a code, or 0 if the table has none */
const char *dpinfo_text(const dpinfo_t *i, uint32_t code);
/* code for a text (select command); returns -1 if unknown */
int32_t dpinfo_code(const dpinfo_t *i, const uint8_t *text, uint32_t len);

/* Boards with a table of their own, by the hash of their product code. */
#define BOARD_CLIMA600    0x93C75E65u   /* "SYEVO0000552": heating circuit controller, not a stove */

/* well-known IDs used by the thermostat entity and the red LED */
#define DPID_STATE        30001u
#define DPID_ERROR        30002u
#define DPID_ROOM_TEMP    30006u
#define DPID_ROOM_TEMP2   50006u   /* 1/100 °C, on some boards */
#define DPID_SETPOINT     20493u
#define DPID_SETPOINT2    21700u   /* setpoint on other boards */
#endif
