/* wo_consoleinfo.c: the module's stand-in for rcheevos' consoleinfo.c, which
 * holds names and memory maps for every console (7.7 KB of the 128 KB code
 * space). The module only runs Wii games; the Wii map is copied from there. */
#include "rc_consoles.h"

const char* rc_console_name(uint32_t console_id)
{
  return console_id == RC_CONSOLE_WII ? "Wii" : "Unknown";
}

static const rc_memory_region_t _rc_memory_regions_wii[] = {
    { 0x00000000U, 0x017FFFFF, 0x80000000U, RC_MEMORY_TYPE_SYSTEM_RAM, "System RAM" },
    { 0x01800000U, 0x0FFFFFFF, 0x81800000U, RC_MEMORY_TYPE_UNUSED, "Unused" },
    { 0x10000000U, 0x13FFFFFF, 0x90000000U, RC_MEMORY_TYPE_SYSTEM_RAM, "System RAM" }
};
static const rc_memory_regions_t rc_memory_regions_wii = { _rc_memory_regions_wii, 3 };
static const rc_memory_regions_t rc_memory_regions_none = { 0, 0 };

const rc_memory_regions_t* rc_console_memory_regions(uint32_t console_id)
{
  return console_id == RC_CONSOLE_WII ? &rc_memory_regions_wii : &rc_memory_regions_none;
}
