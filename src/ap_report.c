/*
 * ap_report.c - see ap_report.h.
 */

#include "ap_report.h"

#include "lwf/lwf_imageio.h"

static unsigned g_count = 0;

unsigned ap_report_count(void) { return g_count; }

void ap_report_load_error(GlobalFunc *global, const char *format,
                          const char *filename, const char *err)
{
    ++g_count;
    lwf_report_load_error(global, format ? format : "APImageIO", filename,
                          (err && err[0]) ? err : "decode failed");
}

void ap_report_save_error(GlobalFunc *global, const char *format,
                          const char *filename, const char *err)
{
    ++g_count;
    lwf_report_save_error(global, format ? format : "APImageIO", filename,
                          (err && err[0]) ? err : "write failed");
}
