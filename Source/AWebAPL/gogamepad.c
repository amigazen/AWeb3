/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright 2026 amigazen project
 *
 * gogamepad.c - HTML5 Gamepad via amigainput.library (AWebGo host)
 *
 * Two digital joyports only.  Missing amigainput.library → GoGamepadInit
 * fails and QJS leaves navigator.getGamepads absent.
 */

#include <exec/types.h>
#include <exec/libraries.h>
#include <string.h>

#include <proto/exec.h>
#include <amigainput/amigainput.h>
#include <proto/amigainput.h>

#include "/Go/go_gamepad.h"
#include "gogamepad.h"

struct Library *AIN_Base = NULL;

struct GoAinPad {
    AIN_DeviceHandle *handle;
    AIN_DeviceID      id;
    ULONG             x_off;
    ULONG             y_off;
    ULONG             b_off;
    char              name[GO_GAMEPAD_ID_MAX];
    BOOL              ok;
};

static APTR            g_ctx = NULL;
static struct GoAinPad g_pads[GO_GAMEPAD_MAX];
static int             g_refcount = 0;
static ULONG           g_mono_ms = 0;

static void
gpad_copy_id(char *dst, const char *src)
{
    ULONG i;

    if (dst == NULL)
        return;
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    for (i = 0; i + 1 < GO_GAMEPAD_ID_MAX && src[i] != '\0'; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

static BOOL
gpad_setup_pad(struct GoAinPad *pad, AIN_DeviceID id)
{
    char namebuf[GO_GAMEPAD_ID_MAX];

    if (pad == NULL || g_ctx == NULL)
        return FALSE;
    memset(pad, 0, sizeof(*pad));
    pad->id = id;
    pad->handle = AIN_ObtainDevice(g_ctx, id);
    if (pad->handle == NULL)
        return FALSE;
    pad->x_off = 0;
    pad->y_off = 1;
    pad->b_off = 2;
    (void)AIN_Query(g_ctx, id, AINQ_AXIS_OFFSET, 0, &pad->x_off,
        sizeof(pad->x_off));
    (void)AIN_Query(g_ctx, id, AINQ_AXIS_OFFSET, 1, &pad->y_off,
        sizeof(pad->y_off));
    (void)AIN_Query(g_ctx, id, AINQ_BUTTON_OFFSET, 0, &pad->b_off,
        sizeof(pad->b_off));
    namebuf[0] = '\0';
    if (!AIN_Query(g_ctx, id, AINQ_DEVNAME, 0, namebuf, sizeof(namebuf)))
        namebuf[0] = '\0';
    if (namebuf[0] == '\0')
        gpad_copy_id(pad->name, "Amiga Joystick");
    else
        gpad_copy_id(pad->name, namebuf);
    pad->ok = TRUE;
    return TRUE;
}

static BOOL
gpad_open_lib(void)
{
    if (AIN_Base != NULL && g_ctx != NULL)
        return TRUE;
    if (AIN_Base == NULL) {
        AIN_Base = OpenLibrary(AMIGAINPUTNAME, 51);
        if (AIN_Base == NULL)
            return FALSE;
    }
    if (g_ctx == NULL) {
        g_ctx = AIN_CreateContext(1, NULL);
        if (g_ctx == NULL) {
            CloseLibrary(AIN_Base);
            AIN_Base = NULL;
            return FALSE;
        }
        memset(g_pads, 0, sizeof(g_pads));
        (void)gpad_setup_pad(&g_pads[0], AIN_DEVICEID_JOYPORT0);
        (void)gpad_setup_pad(&g_pads[1], AIN_DEVICEID_JOYPORT1);
        if (!g_pads[0].ok && !g_pads[1].ok) {
            AIN_DeleteContext(g_ctx);
            g_ctx = NULL;
            CloseLibrary(AIN_Base);
            AIN_Base = NULL;
            return FALSE;
        }
    }
    return TRUE;
}

static void
gpad_release_all(void)
{
    int i;

    for (i = 0; i < GO_GAMEPAD_MAX; i++) {
        if (g_pads[i].handle != NULL && g_ctx != NULL)
            AIN_ReleaseDevice(g_ctx, g_pads[i].handle);
        g_pads[i].handle = NULL;
        g_pads[i].ok = FALSE;
    }
    if (g_ctx != NULL) {
        AIN_DeleteContext(g_ctx);
        g_ctx = NULL;
    }
    if (AIN_Base != NULL) {
        CloseLibrary(AIN_Base);
        AIN_Base = NULL;
    }
}

static BOOL
gpad_fn_open(void)
{
    return gpad_open_lib();
}

static void
gpad_fn_close(void)
{
    /* Refcount handled by GoGamepadExit. */
}

static ULONG
gpad_fn_poll(GoGamepadSnap *out, ULONG max)
{
    ULONG n;
    ULONG i;
    ULONG ts;
    APTR data;
    LONG *vals;

    if (out == NULL || max == 0)
        return 0;
    if (!gpad_open_lib())
        return 0;

    n = GO_GAMEPAD_MAX;
    if (n > max)
        n = max;
    g_mono_ms += 16; /* ~one frame of poll cadence for Gamepad.timestamp */
    ts = g_mono_ms;

    for (i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        gpad_copy_id(out[i].id, g_pads[i].name);
        out[i].timestamp = ts;
        if (!g_pads[i].ok || g_pads[i].handle == NULL) {
            out[i].connected = FALSE;
            continue;
        }
        data = NULL;
        if (!AIN_ReadDevice(g_ctx, g_pads[i].handle, &data) || data == NULL) {
            out[i].connected = FALSE;
            continue;
        }
        vals = (LONG *)data;
        out[i].connected = TRUE;
        out[i].axis_x = vals[g_pads[i].x_off];
        out[i].axis_y = vals[g_pads[i].y_off];
        out[i].button0 = (vals[g_pads[i].b_off] != 0) ? TRUE : FALSE;
    }
    return n;
}

static const GoGamepadFns g_fns = {
    gpad_fn_open,
    gpad_fn_close,
    gpad_fn_poll
};

BOOL GoGamepadInit(void)
{
    if (g_refcount > 0) {
        g_refcount++;
        return TRUE;
    }
    if (!gpad_open_lib())
        return FALSE;
    GoSetGamepadFns(&g_fns);
    g_refcount = 1;
    return TRUE;
}

void GoGamepadExit(void)
{
    if (g_refcount <= 0)
        return;
    g_refcount--;
    if (g_refcount > 0)
        return;
    GoSetGamepadFns(NULL);
    gpad_release_all();
}
