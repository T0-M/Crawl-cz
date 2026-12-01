/* SPDX-License-Identifier: MIT */
#pragma once
#include "fb.h"
#include "input.h"

/* Tiles mode: Debian's crawl-tiles runs in a private Xvfb display at
 * 1280x680 (4x the screen); frames are captured over X and composed into
 * the 320x170 views; keys are sent with XTest. X libraries are loaded at
 * run time, so the console mode works without them. */

enum { TV_FIT, TV_MEDIUM, TV_LARGE, TV_XL };

/* NULL if tiles mode can run; otherwise a short reason to show the user. */
const char *tiles_missing(void);
int  tiles_start(char *err, int errlen);   /* 0 ok */
void tiles_stop(void);                     /* saves (SIGHUP) and shuts down */
int  tiles_running(void);                  /* crawl-tiles still alive */
int  tiles_fd(void);                       /* X connection fd, or -1 */
int  tiles_update(void);                   /* capture if due; 1 if the frame changed */
void tiles_key(const key_event_t *k);
void tiles_render(fb_t *fb, int view);
int  tiles_scroll(int dir);                /* Fn+K/L in zoomed menus; 1 if used */
int  tiles_ready(void);                    /* a first frame has arrived */
