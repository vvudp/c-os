#ifndef COS_LINE_EDIT_H
#define COS_LINE_EDIT_H

#include <cos/fs.h>
#include <stdbool.h>

/* Read one line from the interactive console. False means EOF or device error. */
bool line_read(const char *prompt, char line[COS_PATH_MAX]);
void history_add(const char *line);
int history_show(void);

#endif
