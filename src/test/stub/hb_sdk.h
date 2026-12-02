/* Host stub of the NanoApps SDK: only the functions used by the code under test. */
#ifndef STUB_HB_SDK_H
#define STUB_HB_SDK_H
#include <stdint.h>
#include <stdbool.h>
uint32_t hb_fs_size(const char *path);
uint32_t hb_fs_read(const char *path, void *buf, uint32_t max_size);
bool     hb_fs_remove(const char *path);
typedef struct { uint8_t opaque[0x50]; } hb_dir_t;
bool     hb_fs_exists(const char *path);
bool     hb_fs_dir_open(hb_dir_t *iter, const char *path, bool recursive);
bool     hb_fs_dir_next(hb_dir_t *iter, char *out_name, int out_size, bool *out_is_dir);
void     hb_fs_dir_close(hb_dir_t *iter);
void     hb_trace_log(const char *tag, uint32_t v1, uint32_t v2);
bool     hb_fs_write(const char *path, const void *data, uint32_t size);
uint32_t hb_battery_voltage_mv(void);
uint32_t hb_battery_level_0_to_15(void);
bool     hb_battery_is_charging(void);
#endif
