/* RtlGameInfo.battery_has_save: which loads put the player's battery save back. */
#include <assert.h>
#include "../runner/src/common_rtl.c"

const RtlGameInfo *g_rtl_game_info;

static bool has_save(const uint8_t *sram, size_t size) { return size == 8 && sram[0] == 'S'; }

/* What a load does around snes_saveload, with a state that holds `state`. */
static const char *load(const RtlGameInfo *game, int source, bool rollback,
                        const char *now, const char *state) {
  static uint8 ram[9];
  memcpy(ram, now, 8);
  g_sram = ram; g_sram_size = 8;
  g_rtl_game_info = game;
  s_loading_source = source; s_rollback_load = rollback;
  uint8 *kept = battery_keep_before_load();
  memcpy(g_sram, state, 8);
  battery_keep_after_load(kept);
  s_rollback_load = false;
  return (const char *)ram;
}
int main(void) {
  static const RtlGameInfo off = {.title = "t"}, on = {.title = "t", .battery_has_save = has_save};
  assert(!strcmp(load(&on, 0, false, "S-player", "S-older "), "S-player"));
  assert(!strcmp(load(&on, 9, false, "S-player", "        "), "S-player"));
  assert(!strcmp(load(&on, 0, false, "        ", "S-older "), "S-older "));   /* nothing to keep */
  assert(!strcmp(load(&off, 0, false, "S-player", "S-older "), "S-older "));  /* not opted in */
  assert(!strcmp(load(NULL, 0, false, "S-player", "S-older "), "S-older "));
  assert(!strcmp(load(&on, kRtlStateLoadFile, false, "S-player", "S-older "), "S-older "));
  assert(!strcmp(load(&on, kRtlStateLoadRewind, false, "S-player", "S-older "), "S-older "));
  assert(!strcmp(load(&on, kRtlStateLoadOther, false, "S-player", "S-older "), "S-older "));
  assert(!strcmp(load(&on, 0, true, "S-player", "S-older "), "S-older "));    /* run-ahead, netplay */
  g_sram = NULL; g_sram_size = 0; g_rtl_game_info = &on;
  s_loading_source = 0;
  assert(!battery_keep_before_load());
  puts("battery_keep_test: ok");
  return 0;
}
