// What the engine asks of OpenH264, in plain numbers (engine/src/films.rs). One thread at a time for each of the two.
#include <string.h>

#include "codec_api.h"

extern "C" {

void *films_eye(void) {
    ISVCDecoder *e = nullptr;
    if (WelsCreateDecoder(&e) != 0 || !e) return nullptr;
    int quiet = WELS_LOG_QUIET;
    e->SetOption(DECODER_OPTION_TRACE_LEVEL, &quiet);
    SDecodingParam p;
    memset(&p, 0, sizeof p);
    p.uiTargetDqLayer = 255;
    p.eEcActiveIdc = ERROR_CON_DISABLE;
    p.sVideoProperty.size = sizeof p.sVideoProperty;
    p.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
    if (e->Initialize(&p) != 0) {
        WelsDestroyDecoder(e);
        return nullptr;
    }
    return e;
}

void films_eye_gone(void *eye) {
    ISVCDecoder *e = static_cast<ISVCDecoder *>(eye);
    e->Uninitialize();
    WelsDestroyDecoder(e);
}

// One picture, unpacked: its three planes, and its width, height, and the bytes from row to row in the first and in the other two. They stay until the next one. 0: it is there.
int films_see(void *eye, const unsigned char *b, int n, unsigned char **planes, int *shape) {
    ISVCDecoder *e = static_cast<ISVCDecoder *>(eye);
    SBufferInfo i;
    memset(&i, 0, sizeof i);
    if (e->DecodeFrameNoDelay(b, n, planes, &i) != dsErrorFree) return 1;
    // it keeps a picture back for the case that one behind it is to be shown before it
    if (i.iBufferStatus != 1 && e->FlushFrame(planes, &i) != dsErrorFree) return 2;
    if (i.iBufferStatus != 1 || !planes[0] || !planes[1] || !planes[2] || i.UsrData.sSystemBuffer.iFormat != videoFormatI420) return 3;
    shape[0] = i.UsrData.sSystemBuffer.iWidth;
    shape[1] = i.UsrData.sSystemBuffer.iHeight;
    shape[2] = i.UsrData.sSystemBuffer.iStride[0];
    shape[3] = i.UsrData.sSystemBuffer.iStride[1];
    return 0;
}

}
