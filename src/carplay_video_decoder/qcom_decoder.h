#ifndef VP_QCOM_DECODER_H
#define VP_QCOM_DECODER_H

#include <OMX_Component.h>

/* P5092 libairplay.so enableDecoderOrderMode(true), 0x86ea8.
 * Despite "config" in the extension name, stock uses Get/SetParameter.
 * Keep the returned port and other fields, changing only enable/order. */
#define VP_QCOM_DPB_EXTENSION "OMX.QCOM.index.config.video.DisplayPictureBuffer"
enum { VP_OMX_VERSION = 0x101, VP_QCOM_PICTURE_ORDER_DECODE = 1 };
typedef struct {
    OMX_U32 nSize;
    OMX_VERSIONTYPE nVersion;
    OMX_U32 nPortIndex;
    OMX_BOOL bEnable;
    OMX_U32 eOutputPictureOrder;
} VPQcomDisplayPictureBuffer;

typedef char vp_qcom_dpb_size[sizeof(VPQcomDisplayPictureBuffer) == 20 ? 1 : -1];

#endif
