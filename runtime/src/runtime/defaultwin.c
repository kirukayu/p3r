/*
 * P3R fork (sf194): libnx's default window (its display/default_window.c, the same three functions), so that the display it opens can be asked
 * for its refresh: libnx keeps it to itself, and the system opens a display once a program (screentime.c). These definitions take the place of the
 * library's.
 */

#include <switch.h>

ViDisplay *o2n_default_display(void); /* screentime.c */

static ViDisplay g_display;
static ViLayer g_layer;
static NWindow g_window;

ViDisplay *o2n_default_display(void)
{
    return g_display.initialized ? &g_display : NULL;
}

NWindow *nwindowGetDefault(void)
{
    return &g_window;
}

void __nx_win_init(void)
{
    if (R_SUCCEEDED(viInitialize(ViServiceType_Default))) {
        if (R_SUCCEEDED(viOpenDefaultDisplay(&g_display))) {
            if (R_SUCCEEDED(viCreateLayer(&g_display, &g_layer))) {
                if (R_SUCCEEDED(viSetLayerScalingMode(&g_layer, ViScalingMode_FitToLayer)) &&
                    R_SUCCEEDED(nwindowCreateFromLayer(&g_window, &g_layer))) {
                    nwindowSetDimensions(&g_window, 1280, 720);
                    return;
                }
                viCloseLayer(&g_layer);
            }
            viCloseDisplay(&g_display);
        }
        viExit();
    }
    diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_BadGfxInit));
}

void __nx_win_exit(void)
{
    nwindowClose(&g_window);
    viCloseLayer(&g_layer);
    viCloseDisplay(&g_display);
    viExit();
}
