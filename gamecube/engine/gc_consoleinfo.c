/* gc_consoleinfo.c: stands in for rcheevos' consoleinfo.c (names and memory maps of every
 * console). The GameCube's map is copied from there. */
#include "rc_consoles.h"

const char* rc_console_name(uint32_t console_id)
{
  return console_id == RC_CONSOLE_GAMECUBE ? "GameCube" : "Unknown";
}

static const rc_memory_region_t _rc_memory_regions_gamecube[] = {
    { 0x00000000U, 0x017FFFFF, 0x80000000U, RC_MEMORY_TYPE_SYSTEM_RAM, "System RAM" }
};
static const rc_memory_regions_t rc_memory_regions_gamecube = { _rc_memory_regions_gamecube, 1 };
static const rc_memory_regions_t rc_memory_regions_none = { 0, 0 };

const rc_memory_regions_t* rc_console_memory_regions(uint32_t console_id)
{
  return console_id == RC_CONSOLE_GAMECUBE ? &rc_memory_regions_gamecube : &rc_memory_regions_none;
}
