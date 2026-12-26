/* Sources: the serial-protocol notes collected from community reverse
   engineering and the open-source (MIT) Home Assistant integrations for these
   modules; names and texts are written for this table. Entries seen on only one
   board model are disabled by default. */
#include <stddef.h>
#include <string.h>
#include "dpinfo.h"
#include "stove.h"
#include "stove_link.h"

#define N(a) (uint8_t)(sizeof(a) / sizeof((a)[0]))

static const dpopt_t st_state[] = {
	{ 0, "Off" }, { 1, "Check up" }, { 2, "Ignition" }, { 3, "Stabilisation" },
	{ 4, "Ignition" }, { 5, "Running" }, { 6, "Modulation" }, { 7, "Extinguishing" },
	{ 8, "Safety stop" }, { 9, "Blocked" }, { 10, "Restarting ignition" },
	{ 11, "Standby" }, { 13, "Running" }, { 30, "Ignition" }, { 31, "Ignition" },
	{ 32, "Ignition" }, { 33, "Ignition" }, { 34, "Ignition" } };
static const dpopt_t st_error[] = {
	{ 0, "No error" }, { 1, "Safety thermostat tripped" }, { 2, "Safety pressure switch" },
	{ 3, "Flame out (flue gas temperature dropped)" }, { 4, "Water overtemperature" },
	{ 5, "Flue gas overtemperature" }, { 6, "Pellet thermostat open (burn-back)" }, { 7, "Encoder: no signal" },
	{ 8, "Encoder: fan regulation failed" }, { 9, "Water pressure too low" },
	{ 10, "Water pressure too high" }, { 11, "Clock lost (long power cut)" },
	{ 12, "Ignition failed" }, { 15, "Power supply failure" },
	{ 16, "Display connection lost" }, { 17, "Air flow regulation failed" },
	{ 18, "Power failure or out of pellets" }, { 23, "Boiler, return or buffer sensor open" },
	{ 25, "Burner pot cleaning motor fault" }, { 26, "Cleaning motor fault" },
	{ 27, "Cleaning motor 2 fault" }, { 34, "Depression too low" }, { 35, "Depression too high" },
	{ 39, "Pressure sensor fault" }, { 41, "Air flow too low at check up" },
	{ 42, "Air flow too high" }, { 44, "Door open" }, { 47, "Auger encoder: no signal" },
	{ 48, "Auger encoder: speed not reached" }, { 52, "I/O module fault" },
	{ 57, "Forced draught test failed at check up" } };
static const dpopt_t st_phase[] = {
	{ 0, "Stabilisation" }, { 1, "Power 1" }, { 2, "Power 2" }, { 3, "Power 3" },
	{ 4, "Power 4" }, { 5, "Power 5" }, { 6, "Restarting ignition" },
	{ 7, "Extinguishing" }, { 9, "Modulation" }, { 110, "Off" }, { 120, "Check up" },
	{ 255, "Ignition" }, { 0xFFFF, "Ignition" } };   /* 0xFFFF = -1 */
static const dpopt_t st_onoff[] = { { 0, "Off" }, { 1, "On" } };
static const dpopt_t st_power[] = {
	{ 1, "P1" }, { 2, "P2" }, { 3, "P3" }, { 4, "P4" }, { 5, "P5" }, { 6, "P6" }, { 7, "Auto" } };
static const dpopt_t st_fan[] = {
	{ 1, "1" }, { 2, "2" }, { 3, "3" }, { 4, "4" }, { 5, "5" }, { 6, "6" }, { 7, "Auto" } };
static const dpopt_t st_fuel[] = {
	{ 0, "Pellet" }, { 1, "Wood" }, { 2, "Wood + pellet" }, { 3, "Combi 1" }, { 4, "Combi 2" } };

/* sorted by id */
static const dpinfo_t k_info[] = {
	{ 20005, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "boiler_thermostat_min", "Boiler thermostat minimum", "°C", 0, 0,0, 0,0 },
	{ 20006, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "boiler_thermostat_max", "Boiler thermostat maximum", "°C", 0, 0,0, 0,0 },
	{ 20118, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "service_interval", "Service interval (St)", "h", "mdi:wrench-clock", 0,0, 0,0 },
	{ 20119, DPK_SENSOR, DPF_DIAG, "service_hours", "Hours until service", "h", "mdi:wrench-clock", 0,0, 0,0 },
	{ 20180, DPK_NUMBER, DPF_TEMP, "boiler_target", "Boiler target temperature", "°C", 0, 0,0, 30,90 },
	{ 20182, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "service_password", "Service password", 0, "mdi:key", 0,0, 0,0 },
	{ 20199, DPK_NUMBER, DPF_TEMP, "boiler_target", "Boiler target temperature", "°C", 0, 0,0, 30,90 },
	{ 20205, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "boiler_range_min", "Boiler range minimum", "°C", 0, 0,0, 0,0 },
	{ 20206, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "boiler_range_max", "Boiler range maximum", "°C", 0, 0,0, 0,0 },
	{ 20225, DPK_NUMBER, DPF_DISABLED|DPF_TEMP, "buffer_target", "Buffer target temperature", "°C", 0, 0,0, 20,90 },
	{ 20230, DPK_NUMBER, DPF_DISABLED|DPF_TEMP, "hot_water_target", "Hot water target temperature", "°C", 0, 0,0, 20,80 },
	{ 20364, DPK_SELECT, 0, "power_level", "Power level", 0, "mdi:fire", st_power, N(st_power), 0,0 },
	{ 20379, DPK_SELECT, DPF_DISABLED|DPF_CONFIG, "fuel_mode", "Fuel mode", 0, "mdi:fire", st_fuel, N(st_fuel), 0,0 },
	{ 20493, DPK_NUMBER, DPF_TEMP, "room_setpoint", "Room temperature setpoint", "°C", 0, 0,0, 5,35 },
	{ 20575, DPK_SELECT, 0, "room_fan_level", "Room fan level", 0, "mdi:fan", st_fan, N(st_fan), 0,0 },
	{ 20614, DPK_SELECT, 0, "ducted_fan_level", "Ducted fan level", 0, "mdi:fan", st_fan, N(st_fan), 0,0 },
	{ 20801, DPK_NUMBER, DPF_DISABLED|DPF_CONFIG, "heating_power", "Heating power", 0, 0, 0,0, 0,9 },
	{ 21700, DPK_NUMBER, DPF_TEMP, "room_setpoint", "Room temperature setpoint", "°C", 0, 0,0, 5,35 },
	{ 30001, DPK_TEXT,   0, "state", "State", 0, "mdi:fireplace", st_state, N(st_state), 0,0 },
	{ 30002, DPK_TEXT,   0, "error", "Error", 0, "mdi:alert-circle", st_error, N(st_error), 0,0 },
	{ 30003, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "timer", "Timer", 0, 0, 0,0, 0,0 },
	{ 30004, DPK_TEXT,   DPF_DISABLED|DPF_DIAG, "power_state", "Power state", 0, "mdi:power", st_onoff, N(st_onoff), 0,0 },
	{ 30005, DPK_SENSOR, DPF_TEMP, "exhaust_temperature", "Exhaust temperature", "°C", 0, 0,0, 0,0 },
	{ 30006, DPK_SENSOR, DPF_TEMP, "room_temperature", "Room temperature", "°C", 0, 0,0, 0,0 },
	{ 30007, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "inputs", "Inputs", 0, 0, 0,0, 0,0 },
	{ 30008, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "combustion_fan_target", "Combustion fan target", 0, "mdi:fan", 0,0, 0,0 },
	{ 30009, DPK_SENSOR, DPF_DIAG, "room_fan", "Room fan", 0, "mdi:fan", 0,0, 0,0 },
	{ 30011, DPK_TEXT,   DPF_DIAG, "combustion_phase", "Combustion phase", 0, "mdi:fire", st_phase, N(st_phase), 0,0 },
	{ 30012, DPK_SENSOR, DPF_TEMP, "puffer_temperature", "Boiler (tank) temperature", "°C", 0, 0,0, 0,0 },
	{ 30017, DPK_SENSOR, DPF_TEMP, "boiler_temperature", "Boiler water temperature", "°C", 0, 0,0, 0,0 },
	{ 30020, DPK_SENSOR, DPF_PRESSURE, "water_pressure", "Water pressure", "mbar", 0, 0,0, 0,0 },
	{ 30025, DPK_SENSOR, DPF_DIAG, "combustion_fan_speed", "Combustion fan speed", "rpm", "mdi:fan", 0,0, 0,0 },
	{ 30026, DPK_SENSOR, DPF_DIAG, "air_flow", "Air flow", 0, "mdi:weather-windy", 0,0, 0,0 },
	{ 30033, DPK_SENSOR, DPF_DIAG|DPF_PRESSURE, "exhaust_depression", "Exhaust depression", "Pa", 0, 0,0, 0,0 },
	{ 30040, DPK_SENSOR, DPF_DISABLED|DPF_TEMP, "return_temperature", "Return temperature", "°C", 0, 0,0, 0,0 },
	{ 30044, DPK_SENSOR, DPF_DISABLED|DPF_TEMP, "outside_temperature", "Outside temperature", "°C", 0, 0,0, 0,0 },
	{ 30059, DPK_SENSOR, DPF_DISABLED|DPF_TEMP, "hot_water_temperature", "Hot water temperature", "°C", 0, 0,0, 0,0 },
	{ 30084, DPK_TEXT,   0, "water_pump", "Water pump", 0, "mdi:pump", st_onoff, N(st_onoff), 0,0 },
	{ 30138, DPK_SENSOR, DPF_DIAG|DPF_TEMP, "room_setpoint_active", "Room setpoint (active)", "°C", 0, 0,0, 0,0 },
	{ 40016, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "outputs", "Outputs", 0, 0, 0,0, 0,0 },
	{ 50006, DPK_SENSOR, DPF_TEMP|DPF_CENTI, "room_temperature_precise", "Room temperature (precise)", "°C", 0, 0,0, 0,0 },
	{ 50010, DPK_SENSOR, DPF_DIAG|DPF_CENTI, "auger_speed", "Auger speed (Co)", 0, "mdi:screw-lag", 0,0, 0,0 },
	{ 50030, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_CENTI, "oxygen", "Oxygen", "%", 0, 0,0, 0,0 },
	{ 50033, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_PRESSURE|DPF_CENTI, "air_depression_precise", "Exhaust depression (precise)", "Pa", 0, 0,0, 0,0 },
	{ 50138, DPK_SENSOR, DPF_DISABLED|DPF_TEMP|DPF_CENTI, "room_thermostat_temperature", "Room setpoint (active, precise)", "°C", 0, 0,0, 0,0 },
};

/* Clima600 (Tiemme SY250 family), sorted by id: B for 2xxxx, J for 3xxxx.
   Names without UNC: the values on the controller's display fit only here
   (THS300: also changed at the same time). The others fit in more than one
   place, or are not on the display, and are concluded from their order. What T1-T5 measure depends
   on the system chosen on the controller; the names are those of system 6.
   Ranges: the stricter of the controller's display and its manual. */
#define UNC " (unconfirmed)"
/* relay outputs P1-P6 = bits 0-5 of J30016, used as in system 6 */
static const dpopt_t c6_out[] = {
	{ 0, "P1 (not used in system 6)" }, { 1, "P2 (not used in system 6)" },
	{ 2, "P3 mixer opens" }, { 3, "P4 mixer closes" },
	{ 4, "P5 burner request" UNC }, { 5, "P6 heating pump" },
	{ 6, "Bit 6 (unknown)" }, { 7, "Bit 7 (unknown)" } };
static const dpinfo_t k_clima600[] = {
	{ 20012, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim000", "TIM000 frost protection pump run time", "s", 0, 0,0, 1,600 },
	{ 20013, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim001", "TIM001 frost protection pump pause", "min", 0, 0,0, 0,600 },
	{ 20015, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim002", "TIM002 mixer total closing time", "s", 0, 0,0, 1,300 },
	{ 20016, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim003", "TIM003 mixer total opening time", "s", 0, 0,0, 1,300 },
	{ 20017, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim004", "TIM004 mixer check time", "s", 0, 0,0, 0,300 },
	{ 20022, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim008", "TIM008 mixer closing step", "s", 0, 0,0, 1,60 },
	{ 20023, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim009", "TIM009 mixer opening step", "s", 0, 0,0, 1,60 },
	{ 20024, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim005", "TIM005 pump anti-block interval", "d", 0, 0,0, 1,30 },
	{ 20025, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim006", "TIM006 pump anti-block run time", "min", 0, 0,0, 1,30 },
	{ 20036, DPK_SENSOR, DPF_DIAG|DPF_DECI, "cou001", "COU001 heating curve" UNC, 0, 0, 0,0, 0,24 },
	{ 20039, DPK_SENSOR, DPF_DIAG, "ths403", "THS403 day correction", "K", 0, 0,0, -10,50 },
	{ 20040, DPK_SENSOR, DPF_DIAG, "ths404", "THS404 night correction", "K", 0, 0,0, -30,10 },
	{ 20043, DPK_SENSOR, DPF_DIAG|DPF_TEMP, "ths405", "THS405 flow safety limit" UNC, "°C", 0, 0,0, 20,90 },
	{ 20044, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "hys405", "HYS405 hysteresis" UNC, "K", 0, 0,0, 0,10 },
	{ 20076, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "ths201", "THS201 burner request stop" UNC, "°C", 0, 0,0, 0,80 },
	{ 20077, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "hys201", "HYS201 hysteresis" UNC, "K", 0, 0,0, 0,20 },
	{ 20078, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "ths300", "THS300 burner request start", "K", 0, 0,0, 0,80 },
	{ 20079, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "hys300", "HYS300 hysteresis" UNC, "K", 0, 0,0, 0,10 },
	{ 20086, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "ths301", "THS301 heating pump minimum" UNC, "°C", 0, 0,0, 0,80 },
	{ 20087, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "hys301", "HYS301 hysteresis" UNC, "K", 0, 0,0, 0,20 },
	{ 20088, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "ths407", "THS407 maximum flow temperature" UNC, "°C", 0, 0,0, 20,90 },
	{ 20089, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "hys407", "HYS407 hysteresis" UNC, "K", 0, 0,0, 0,10 },
	{ 20094, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim011", "TIM011 anti-legionella hold time", "min", 0, 0,0, 1,100 },
	{ 20095, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "tim012", "TIM012 anti-legionella interval", "h", 0, 0,0, 1,480 },
	{ 20098, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "ths408", "THS408 minimum flow temperature", "°C", 0, 0,0, 10,90 },
	{ 20099, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "hys408", "HYS408 hysteresis" UNC, "K", 0, 0,0, 0,10 },
	{ 30016, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_BITS, "outputs", "Outputs P1-P6", 0, 0, c6_out,8, 0x3C,0 },
	{ 30069, DPK_SENSOR, DPF_TEMP, "t1", "T1 outside", "°C", 0, 0,0, 0,0 },
	{ 30070, DPK_SENSOR, DPF_TEMP, "t2", "T2 buffer bottom", "°C", 0, 0,0, 0,0 },
	{ 30071, DPK_SENSOR, DPF_TEMP, "t3", "T3 buffer middle", "°C", 0, 0,0, 0,0 },
	{ 30072, DPK_SENSOR, DPF_TEMP, "t4", "T4 heating flow", "°C", 0, 0,0, 0,0 },
	{ 30073, DPK_SENSOR, DPF_TEMP, "t5", "T5 buffer top", "°C", 0, 0,0, 0,0 },
};

const dpinfo_t *dpinfo_find(uint32_t key)
{
	uint32_t id = DP_ID(key);
	int lo = 0, hi = (int)(sizeof(k_info) / sizeof(k_info[0])) - 1;
	if (stove_link_board() == BOARD_CLIMA600) {
		uint32_t i;
		if (DP_LETTER(key) != (id < 30000u ? 'B' : 'J')) return 0;
		for (i = 0; i < sizeof(k_clima600) / sizeof(k_clima600[0]); i++)
			if (k_clima600[i].id == id) return &k_clima600[i];
		return 0;
	}
	while (lo <= hi) {
		int m = (lo + hi) / 2;
		if (k_info[m].id == id) return &k_info[m];
		if (k_info[m].id < id) lo = m + 1; else hi = m - 1;
	}
	return 0;
}

const char *dpinfo_text(const dpinfo_t *i, uint32_t code)
{
	uint8_t k;
	if (!i || !i->opts || (i->flags & DPF_BITS)) return 0;
	if ((int32_t)code < 0 && (int32_t)code >= -32768) code &= 0xFFFFu;
	for (k = 0; k < i->nopts; k++) if (i->opts[k].code == code) return i->opts[k].text;
	return 0;
}

int32_t dpinfo_code(const dpinfo_t *i, const uint8_t *text, uint32_t len)
{
	uint8_t k;
	if (!i || !i->opts) return -1;
	for (k = 0; k < i->nopts; k++)
		if (strlen(i->opts[k].text) == len && !memcmp(i->opts[k].text, text, len)) return i->opts[k].code;
	return -1;
}
