/* FIntRect is returned in x0 (min) and x1 (max). All native paths merge at
 * this sized return, including the Android profile and cached-size paths.
 * Let the native function perform its normal bookkeeping before returning
 * the dimensions selected at boot. */
static void install_display_resolution(so_module *module) {
  const char *symbol = "_ZN14FAndroidWindow13GetScreenRectEv";
  if (!so_try_find_addr_rx(module, symbol))
    fatal_error("PES display resolution entry not found");
  uint32_t *rect = (uint32_t *)so_find_addr(module, symbol);
  static const uint32_t expected[] = {0x2a1403e1, 0xb3607ec1, 0xa9477bfd, 0xa9464ff4};
  if (memcmp(rect + 0x514/4, expected, sizeof(expected)) || rect[0x53c/4] != 0xd65f03c0)
    fatal_error("Unexpected PES display resolution layout");
  const uint32_t width = (uint32_t)screen_width;
  const uint32_t height = (uint32_t)screen_height;
  rect[0x514/4] = 0x52800001u | (width << 5);  /* movz w1, width */
  rect[0x518/4] = 0xf2c00001u | (height << 5); /* movk x1, height, lsl #32 */

  const char *surface = "_ZN14FAndroidWindow20CalculateSurfaceSizeEPvRiS1_";
  if (!so_try_find_addr_rx(module, surface))
    fatal_error("PES display surface entry not found");
  uint32_t *size = (uint32_t *)so_find_addr(module, surface);
  static const uint32_t expected_size[] = {
    0x1ac90d08, 0x1b097d08, 0xb9000288, 0xb9400268, 0x1ac90d08, 0x1b097d08,
  };
  if (memcmp(size + 0x36c/4, expected_size, sizeof(expected_size)) ||
      size[0x384/4] != 0xb9000268)
    fatal_error("Unexpected PES display surface layout");
  size[0x36c/4] = 0x52800008u | (width << 5);
  size[0x370/4] = 0xd503201fu;
  size[0x378/4] = 0x52800008u | (height << 5);
  size[0x37c/4] = 0xd503201fu;
  size[0x380/4] = 0xd503201fu;
}
