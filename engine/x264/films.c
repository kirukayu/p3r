/* What the engine asks of x264, in plain numbers (engine/src/films.rs). */
#include <stdint.h>
#include <string.h>

#include "x264.h"

static int put(const x264_nal_t *nal, int n, unsigned char *out, int room)
{
    int k = 0, i;
    for (i = 0; i < n; i++) {
        if (nal[i].i_type == NAL_SEI) continue; /* x264's words about itself */
        if (nal[i].i_payload > room - k) return -1;
        memcpy(out + k, nal[i].p_payload, nal[i].i_payload);
        k += nal[i].i_payload;
    }
    return k;
}

/* n pictures, their planes one behind the other without a gap, in their new form, one behind the other: how long each is goes to sizes. alone: which are to stand for themselves. quality: x264's "crf"
   in tenths. quick: 0 nothing but C, for trials. Below 0: it cannot be done, or does not fit. No clock, no count of threads and no kind of processor has a say in what comes out. */
int films_write(const unsigned char *pictures, int n, int w, int h, const unsigned char *alone, int quality, int quick, unsigned char *out, int room, int *sizes)
{
    x264_param_t p;
    x264_picture_t in, made;
    x264_nal_t *nal;
    x264_t *e;
    int i, k, got = 0, at = 0, count;
    if (x264_param_default_preset(&p, "faster", NULL) < 0) return -2;
    p.i_log_level = X264_LOG_NONE;
    p.analyse.b_psy = 0; /* as near to the film as the bytes allow, not as sharp as it may look: a fifth smaller at the same distance, with the one below */
    p.rc.f_aq_strength = 0.7f;
    p.i_width = w;
    p.i_height = h;
    p.i_csp = X264_CSP_I420;
    p.i_fps_num = p.i_timebase_den = 30;
    p.i_fps_den = p.i_timebase_num = 1;
    p.b_vfr_input = 0;
    p.i_threads = p.i_lookahead_threads = 1;
    p.b_sliced_threads = 0;
    p.i_sync_lookahead = 0;
    p.b_deterministic = p.b_cpu_independent = 1;
    if (!quick) p.cpu = 0;
    p.i_keyint_max = X264_KEYINT_MAX_INFINITE; /* where one stood for itself in the film, one does in the new one, and nowhere else */
    p.i_scenecut_threshold = 0;
    p.i_bframe = 0;
    p.i_level_idc = 40;
    p.vui.i_sar_width = p.vui.i_sar_height = 1; /* as the films say it themselves: a film may hold old and new runs, and whoever reads it begins anew where this changes */
    p.rc.i_rc_method = X264_RC_CRF;
    p.rc.f_rf_constant = quality / 10.0f;
    p.b_repeat_headers = p.b_annexb = p.b_aud = 1;
    if (x264_param_apply_profile(&p, "high") < 0 || !(e = x264_encoder_open(&p))) return -3;
    for (i = 0; got < n; i++) {
        x264_picture_init(&in);
        in.img.i_csp = X264_CSP_I420;
        in.img.i_plane = 3;
        in.img.i_stride[0] = w;
        in.img.i_stride[1] = in.img.i_stride[2] = w / 2;
        if (i < n) {
            in.img.plane[0] = (unsigned char *)pictures + (int64_t)i * w * h * 3 / 2;
            in.img.plane[1] = in.img.plane[0] + w * h;
            in.img.plane[2] = in.img.plane[1] + w * h / 4;
            in.i_type = alone[i] ? X264_TYPE_IDR : X264_TYPE_P;
            in.i_pts = i;
        } else if (!x264_encoder_delayed_frames(e)) {
            break;
        }
        k = x264_encoder_encode(e, &nal, &count, i < n ? &in : NULL, &made);
        if (k < 0) break;
        if (!k) continue;
        k = put(nal, count, out + at, room - at);
        if (k < 0 || made.i_pts != got) break;
        sizes[got++] = k;
        at += k;
    }
    x264_encoder_close(e);
    return got == n ? at : -4;
}
