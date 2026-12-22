/* Keep both final 1 KiB pages free even after CubeMX regenerates its main script. */
__fanmaster_settings_start = 0x0800F800;
ASSERT(LOADADDR(.data) + SIZEOF(.data) <= __fanmaster_settings_start &&
       LOADADDR(.tdata) + SIZEOF(.tdata) <= __fanmaster_settings_start,
       "Fanmaster firmware overlaps its settings pages")
