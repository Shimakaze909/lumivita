#ifndef STTEXT_H
#define STTEXT_H

#include <stdint.h>

void st_init(void);                                  /* call once at startup */
void st_text(int x, int y, const char *s, uint32_t col); /* y = top of line */
void st_text_r(int x, int y, const char *s, uint32_t col);
int  st_text_w(const char *s);

#endif
