/* The report of mise run resolve-check: the library built with TA_RESOLVE_CHECK calls
 * ta_resolve_report for each difference between the resolve pass's facts and the scanner's; this
 * file, linked beside it into the CLI and the drivers, appends each as one line to the file
 * $TA_RESOLVE_REPORT (standard error without it):
 *
 *   category <TAB> source name:line:column <TAB> scanner <TAB> pass <TAB> the line's text
 *
 * A "source" line ends each source: its tokens and the pass's references. */
#define _POSIX_C_SOURCE 200809L
#include "resolve.h"

#include <stdio.h>
#include <stdlib.h>

void ta_resolve_report(const ta_resolve_difference *difference)
{
    const ta_tinyscript_source *source = difference->source;
    uint32_t line = 1, column = 1, begin = 0;
    for (uint32_t at = 0; at < difference->at && at < source->text.length; ++at) {
        if (source->text.data[at] == '\n') {
            ++line;
            column = 1;
            begin = at + 1;
        } else ++column;
    }
    uint32_t end = begin;
    while (end < source->text.length && source->text.data[end] != '\n' && end - begin < 160) ++end;
    const char *path = getenv("TA_RESOLVE_REPORT");
    FILE *file = path ? fopen(path, "a") : stderr;
    if (!file) return;
    char text[512];
    int length = snprintf(text, sizeof text, "%s\t%.*s:%u:%u\t%u\t%u\t%.*s\n", difference->category,
                          (int)source->name.length, (const char *)source->name.data, line, column,
                          difference->scanner, difference->pass,
                          difference->category[0] == 's' && difference->category[1] == 'o' ? 0 : (int)(end - begin),
                          (const char *)source->text.data + begin);
    if (length > 0) fwrite(text, 1, (size_t)length < sizeof text ? (size_t)length : sizeof text - 1, file);
    if (path) fclose(file);
}
