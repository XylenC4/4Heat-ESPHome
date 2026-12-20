#include <stddef.h>
#include "dpinfo.h"

#define N(a) (uint8_t)(sizeof(a) / sizeof((a)[0]))

static const char *const st_state[] = {
	"Off", "Check up", "Ignition", "Stabilisation", "Ignition", "Running",
	"Modulation", "Extinguishing", "Safety stop", "Blocked", "Restarting ignition",
	"Standby", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	"Ignition", "Ignition", "Ignition", "Ignition", "Ignition" };
static const char *const st_error[] = {
	"No error", "Safety thermostat tripped", "Safety pressure switch",
	"Flue gas temperature too low", "Water overtemperature",
	"Flue gas overtemperature", 0, "Encoder: no signal",
	"Encoder: fan regulation failed", "Water pressure too low",
	"Water pressure too high", "Clock lost (long power cut)", "Ignition failed",
	0, 0, "Power supply failure", 0, 0, "Power supply failure" };
static const char *const st_onoff[] = { "Off", "On" };
static const char *const st_power[] = { 0, "P1", "P2", "P3", "P4", "P5", "P6", "Auto" };
static const char *const st_fan[]   = { 0, "1", "2", "3", "4", "5", "6", "Auto" };

/* sorted by id */
static const dpinfo_t k_info[] = {
	{ 20005, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "boiler_thermostat_min", "Boiler thermostat minimum", "°C", 0, 0,0, 0,0 },
	{ 20006, DPK_SENSOR, DPF_DISABLED|DPF_DIAG|DPF_TEMP, "boiler_thermostat_max", "Boiler thermostat maximum", "°C", 0, 0,0, 0,0 },
	{ 20118, DPK_SENSOR, DPF_DIAG, "service_hours", "Hours until service", "h", "mdi:wrench-clock", 0,0, 0,0 },
	{ 20180, DPK_NUMBER, DPF_TEMP, "boiler_target", "Boiler target temperature", "°C", 0, 0,0, 30,90 },
	{ 20182, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "service_password", "Service password", 0, "mdi:key", 0,0, 0,0 },
	{ 20199, DPK_NUMBER, DPF_TEMP, "boiler_target", "Boiler target temperature", "°C", 0, 0,0, 30,90 },
	{ 20364, DPK_SELECT, 0, "power_level", "Power level", 0, "mdi:fire", st_power, N(st_power), 0,0 },
	{ 20493, DPK_NUMBER, DPF_TEMP, "room_setpoint", "Room temperature setpoint", "°C", 0, 0,0, 5,35 },
	{ 20575, DPK_SELECT, 0, "room_fan_level", "Room fan level", 0, "mdi:fan", st_fan, N(st_fan), 0,0 },
	{ 20801, DPK_NUMBER, DPF_DISABLED|DPF_CONFIG, "heating_power", "Heating power", 0, 0, 0,0, 0,9 },
	{ 21700, DPK_NUMBER, DPF_TEMP, "room_setpoint", "Room temperature setpoint", "°C", 0, 0,0, 5,35 },
	{ 30001, DPK_TEXT,   0, "state", "State", 0, "mdi:fireplace", st_state, N(st_state), 0,0 },
	{ 30002, DPK_TEXT,   0, "error", "Error", 0, "mdi:alert-circle", st_error, N(st_error), 0,0 },
	{ 30003, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "timer", "Timer", 0, 0, 0,0, 0,0 },
	{ 30004, DPK_TEXT,   0, "power_state", "Power state", 0, "mdi:power", st_onoff, N(st_onoff), 0,0 },
	{ 30005, DPK_SENSOR, DPF_TEMP, "exhaust_temperature", "Exhaust temperature", "°C", 0, 0,0, 0,0 },
	{ 30006, DPK_SENSOR, DPF_TEMP, "room_temperature", "Room temperature", "°C", 0, 0,0, 0,0 },
	{ 30007, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "inputs", "Inputs", 0, 0, 0,0, 0,0 },
	{ 30008, DPK_SENSOR, DPF_DIAG, "combustion_fan_target", "Combustion fan target speed", "rpm", "mdi:fan", 0,0, 0,0 },
	{ 30009, DPK_SENSOR, DPF_DIAG, "room_fan", "Room fan", 0, "mdi:fan", 0,0, 0,0 },
	{ 30011, DPK_SENSOR, DPF_DIAG, "auger_level", "Auger level", 0, "mdi:screw-lag", 0,0, 0,0 },
	{ 30012, DPK_SENSOR, DPF_TEMP, "puffer_temperature", "Puffer temperature", "°C", 0, 0,0, 0,0 },
	{ 30017, DPK_SENSOR, DPF_TEMP, "boiler_temperature", "Boiler water temperature", "°C", 0, 0,0, 0,0 },
	{ 30020, DPK_SENSOR, DPF_PRESSURE, "water_pressure", "Water pressure", "mbar", 0, 0,0, 0,0 },
	{ 30025, DPK_SENSOR, DPF_DIAG, "combustion_fan_speed", "Combustion fan speed", "rpm", "mdi:fan", 0,0, 0,0 },
	{ 30026, DPK_SENSOR, DPF_DIAG, "air_flow", "Air flow", 0, "mdi:weather-windy", 0,0, 0,0 },
	{ 30033, DPK_SENSOR, DPF_DIAG|DPF_PRESSURE, "exhaust_depression", "Exhaust depression", "Pa", 0, 0,0, 0,0 },
	{ 30084, DPK_TEXT,   0, "water_pump", "Water pump", 0, "mdi:pump", st_onoff, N(st_onoff), 0,0 },
	{ 40016, DPK_SENSOR, DPF_DISABLED|DPF_DIAG, "outputs", "Outputs", 0, 0, 0,0, 0,0 },
	{ 50001, DPK_TEXT,   DPF_DIAG, "auger", "Auger", 0, "mdi:screw-lag", st_onoff, N(st_onoff), 0,0 },
	{ 50006, DPK_SENSOR, DPF_TEMP|DPF_CENTI, "room_temperature_precise", "Room temperature (precise)", "°C", 0, 0,0, 0,0 },
	{ 50010, DPK_SENSOR, DPF_DIAG, "auger_cycle", "Auger cycle (Co)", 0, "mdi:screw-lag", 0,0, 0,0 },
};

const dpinfo_t *dpinfo_find(uint32_t id)
{
	int lo = 0, hi = (int)(sizeof(k_info) / sizeof(k_info[0])) - 1;
	while (lo <= hi) {
		int m = (lo + hi) / 2;
		if (k_info[m].id == id) return &k_info[m];
		if (k_info[m].id < id) lo = m + 1; else hi = m - 1;
	}
	return 0;
}

const char *dpinfo_text(const dpinfo_t *i, uint32_t code)
{
	if (!i || !i->opts || code >= i->nopts) return 0;
	return i->opts[code];
}
