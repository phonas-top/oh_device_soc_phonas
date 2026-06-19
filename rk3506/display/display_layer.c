/*
 * Copyright (c) 2021 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "display_layer.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <securec.h>
#include "hdf_log.h"
#include "display_type.h"

#define DEV_ID             0
#define LAYER_ID           0
#define FB_PATH            "/dev/fb0"
#define DISP_WIDTH         320
#define DISP_HEIGHT        240
#define BITS_PER_PIXEL     32
#define BITS_TO_BYTE       8
#define RGBA_BYTES_PER_PIXEL 4

struct LayerPrivate {
    int32_t  fd;
    uint32_t width;
    uint32_t height;
    int32_t  pitch;
    void     *fbAddr;
    uint32_t fbSize;
    void     *layerAddr;
    PixelFormat pixFmt;
    uint32_t fbBpp;
    uint32_t fbPitch;
    uint32_t fbMapSize;
    struct fb_var_screeninfo fbVar;
};

static struct LayerPrivate *GetLayerInstance(void)
{
    static struct LayerPrivate layerPriv = {
        .fd = -1,
        .width = DISP_WIDTH,
        .height = DISP_HEIGHT,
        .pixFmt = PIXEL_FMT_RGBA_8888,
    };
    return &layerPriv;
}

static int32_t InitDisplay(uint32_t devId)
{
    if (devId != DEV_ID) {
        HDF_LOGE("%s: devId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    return DISPLAY_SUCCESS;
}

static int32_t DeinitDisplay(uint32_t devId)
{
    if (devId != DEV_ID) {
        HDF_LOGE("%s: devId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    return DISPLAY_SUCCESS;
}

static uint32_t SafeFrameSize(uint32_t pitch, uint32_t height)
{
    uint64_t size = (uint64_t)pitch * height;

    if (size > UINT32_MAX) {
        return 0;
    }
    return (uint32_t)size;
}

static void ClearFb(struct LayerPrivate *priv)
{
    if (priv->fbAddr == NULL || priv->fbMapSize == 0) {
        return;
    }

    (void)memset_s(priv->fbAddr, priv->fbMapSize, 0x00, priv->fbMapSize);
}

static int32_t InitFbInfo(struct LayerPrivate *priv)
{
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    uint32_t minFbSize;

    priv->fbBpp = BITS_PER_PIXEL;
    priv->fbPitch = priv->pitch;
    priv->fbMapSize = priv->fbSize;
    (void)memset_s(&priv->fbVar, sizeof(priv->fbVar), 0, sizeof(priv->fbVar));

    if (ioctl(priv->fd, FBIOGET_VSCREENINFO, &var) < 0) {
        HDF_LOGE("%s: FBIOGET_VSCREENINFO failed, fallback to 32bpp, errno: %d", __func__, errno);
        return DISPLAY_SUCCESS;
    }
    if (ioctl(priv->fd, FBIOGET_FSCREENINFO, &fix) < 0) {
        HDF_LOGE("%s: FBIOGET_FSCREENINFO failed, fallback to 32bpp, errno: %d", __func__, errno);
        return DISPLAY_SUCCESS;
    }

    if (var.bits_per_pixel != 16 && var.bits_per_pixel != 32) {
        HDF_LOGE("%s: unsupported fb bpp %u", __func__, var.bits_per_pixel);
        return DISPLAY_NOT_SUPPORT;
    }

    priv->fbPitch = fix.line_length;
    if (priv->fbPitch == 0) {
        priv->fbPitch = priv->width * var.bits_per_pixel / BITS_TO_BYTE;
    }

    minFbSize = SafeFrameSize(priv->fbPitch, priv->height);
    if (minFbSize == 0) {
        HDF_LOGE("%s: invalid fb frame size", __func__);
        return DISPLAY_FAILURE;
    }

    priv->fbMapSize = fix.smem_len;
    if (priv->fbMapSize == 0) {
        priv->fbMapSize = minFbSize;
    }
    if (priv->fbMapSize < minFbSize) {
        HDF_LOGE("%s: fb size too small, mapSize = %u, need = %u", __func__, priv->fbMapSize, minFbSize);
        return DISPLAY_FAILURE;
    }

    priv->fbBpp = var.bits_per_pixel;
    priv->fbVar = var;
    HDF_LOGI("%s: fb bpp = %u, fbPitch = %u, fbMapSize = %u, rgba = %u:%u %u:%u %u:%u %u:%u",
        __func__, priv->fbBpp, priv->fbPitch, priv->fbMapSize,
        var.red.offset, var.red.length, var.green.offset, var.green.length,
        var.blue.offset, var.blue.length, var.transp.offset, var.transp.length);
    return DISPLAY_SUCCESS;
}

static uint32_t ColorToFbField(uint32_t value, const struct fb_bitfield *field)
{
    if (field->length == 0) {
        return 0;
    }
    if (field->length >= 8) {
        return value << field->offset;
    }
    return (value >> (8 - field->length)) << field->offset;
}

static uint16_t Rgba8888ToFb16(const uint8_t *color, const struct fb_var_screeninfo *var)
{
    uint32_t red = color[0];
    uint32_t green = color[1];
    uint32_t blue = color[2];

    return (uint16_t)(ColorToFbField(red, &var->red) |
        ColorToFbField(green, &var->green) |
        ColorToFbField(blue, &var->blue));
}

static int32_t FlushRgb565(struct LayerPrivate *priv, const LayerBuffer *buffer)
{
    const uint8_t *srcLine = (const uint8_t *)buffer->data.virAddr;
    uint8_t *dstLine = (uint8_t *)priv->fbAddr;

    for (uint32_t y = 0; y < priv->height; y++) {
        const uint8_t *src = srcLine;
        uint16_t *dst = (uint16_t *)dstLine;

        for (uint32_t x = 0; x < priv->width; x++) {
            dst[x] = Rgba8888ToFb16(&src[x * RGBA_BYTES_PER_PIXEL], &priv->fbVar);
        }

        srcLine += buffer->pitch;
        dstLine += priv->fbPitch;
    }
    return DISPLAY_SUCCESS;
}

static int32_t FlushMemcpy(struct LayerPrivate *priv, const LayerBuffer *buffer)
{
    uint8_t *dstLine = (uint8_t *)priv->fbAddr;
    const uint8_t *srcLine = (const uint8_t *)buffer->data.virAddr;
    uint32_t lineSize = priv->width * BITS_PER_PIXEL / BITS_TO_BYTE;

    for (uint32_t y = 0; y < priv->height; y++) {
        int32_t ret = memcpy_s(dstLine, priv->fbPitch, srcLine, lineSize);
        if (ret != EOK) {
            HDF_LOGE("%s: memcpy_s fail, ret %d", __func__, ret);
            return ret;
        }
        srcLine += buffer->pitch;
        dstLine += priv->fbPitch;
    }
    return DISPLAY_SUCCESS;
}

static int32_t CreateLayer(uint32_t devId, const LayerInfo *layerInfo, uint32_t *layerId)
{
    if (layerInfo == NULL || layerId == NULL) {
        HDF_LOGE("%s: pointer is null", __func__);
        return DISPLAY_NULL_PTR;
    }
    if (devId != DEV_ID) {
        HDF_LOGE("%s: devId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    if (layerInfo->width <= 0 || layerInfo->height <= 0) {
        HDF_LOGE("%s: invalid layer size %d x %d", __func__, layerInfo->width, layerInfo->height);
        return DISPLAY_FAILURE;
    }
    int32_t ret;
    struct LayerPrivate *priv = GetLayerInstance();
    priv->width = (uint32_t)layerInfo->width;
    priv->height = (uint32_t)layerInfo->height;
    priv->pitch = priv->width * BITS_PER_PIXEL / BITS_TO_BYTE;
    priv->fbSize = SafeFrameSize(priv->pitch, priv->height);
    if (priv->fbSize == 0) {
        HDF_LOGE("%s: invalid layer frame size", __func__);
        return DISPLAY_FAILURE;
    }

    priv->fd = open(FB_PATH, O_RDWR, 0);
    if (priv->fd < 0) {
        HDF_LOGE("%s: open fb dev failed", __func__);
        return DISPLAY_FD_ERR;
    }

    ret = InitFbInfo(priv);
    if (ret != DISPLAY_SUCCESS) {
        close(priv->fd);
        priv->fd = -1;
        return ret;
    }

    priv->fbAddr = (void *)mmap(NULL, priv->fbMapSize, PROT_READ | PROT_WRITE, MAP_SHARED, priv->fd, 0);
    if (priv->fbAddr == MAP_FAILED) {
        HDF_LOGE("%s: mmap fb address failure, errno: %d", __func__, errno);
        close(priv->fd);
        priv->fd = -1;
        priv->fbAddr = NULL;
        priv->fbPitch = 0;
        priv->fbMapSize = 0;
        return DISPLAY_FAILURE;
    }
    ClearFb(priv);
    *layerId = LAYER_ID;
    HDF_LOGI("%s: open layer success", __func__);
    return DISPLAY_SUCCESS;
}

static int32_t CloseLayer(uint32_t devId, uint32_t layerId)
{
    if (devId != DEV_ID) {
        HDF_LOGE("%s: devId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    if (layerId != LAYER_ID) {
        HDF_LOGE("%s: layerId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    struct LayerPrivate *priv = GetLayerInstance();
    if (priv->layerAddr != NULL) {
        free(priv->layerAddr);
        priv->layerAddr = NULL;
    }
    if (priv->fbAddr != NULL) {
        munmap(priv->fbAddr, priv->fbMapSize);
        priv->fbAddr = NULL;
    }
    if (priv->fd >= 0) {
        close(priv->fd);
    }
    priv->fd = -1;
    priv->pitch = 0;
    priv->fbSize = 0;
    priv->fbPitch = 0;
    priv->fbMapSize = 0;
    return DISPLAY_SUCCESS;
}

static int32_t GetDisplayInfo(uint32_t devId, DisplayInfo *dispInfo)
{
    if (dispInfo == NULL) {
        HDF_LOGE("%s: dispInfo is null", __func__);
        return DISPLAY_NULL_PTR;
    }
    if (devId != DEV_ID) {
        HDF_LOGE("%s: devId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    struct LayerPrivate *priv = GetLayerInstance();
    dispInfo->width = priv->width;
    dispInfo->height = priv->height;
    dispInfo->rotAngle = ROTATE_NONE;
    HDF_LOGD("%s: width = %u, height = %u, rotAngle = %u", __func__, dispInfo->width,
        dispInfo->height, dispInfo->rotAngle);
    return DISPLAY_SUCCESS;
}

static int32_t Flush(uint32_t devId, uint32_t layerId, LayerBuffer *buffer)
{
    int32_t ret;
    if (devId != DEV_ID) {
        HDF_LOGE("%s: devId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    if (layerId != LAYER_ID) {
        HDF_LOGE("%s: layerId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    if (buffer == NULL) {
        HDF_LOGE("%s: buffer is null", __func__);
        return DISPLAY_FAILURE;
    }
    if (buffer->data.virAddr == NULL) {
        HDF_LOGE("%s: buffer address is null", __func__);
        return DISPLAY_NULL_PTR;
    }

    /*HDF_LOGD("%s: width = %d, height = %d, pixFormat = %d, pitch = %d", __func__, buffer->width,
        buffer->height, buffer->pixFormat, buffer->pitch);*/
    struct LayerPrivate *priv = GetLayerInstance();
    if (priv->fbAddr == NULL) {
        HDF_LOGE("%s: framebuffer address is null", __func__);
        return DISPLAY_FAILURE;
    }
    if ((uint32_t)buffer->width != priv->width || (uint32_t)buffer->height != priv->height) {
        HDF_LOGE("%s: buffer size mismatch, buffer = %d x %d, layer = %u x %u",
            __func__, buffer->width, buffer->height, priv->width, priv->height);
        return DISPLAY_FAILURE;
    }

    if (priv->fbBpp == 16) {
        ret = FlushRgb565(priv, buffer);
    } else if (priv->fbBpp == 32) {
        ret = FlushMemcpy(priv, buffer);
    } else {
        HDF_LOGE("%s: unsupported fb bpp %u", __func__, priv->fbBpp);
        return DISPLAY_NOT_SUPPORT;
    }
    if (ret != DISPLAY_SUCCESS) {
        HDF_LOGE("%s: flush failed, ret %d", __func__, ret);
        return ret;
    }
    return DISPLAY_SUCCESS;
}

static int32_t GetLayerBuffer(uint32_t devId, uint32_t layerId, LayerBuffer *buffer)
{
    if (buffer == NULL) {
        HDF_LOGE("%s: buffer is null", __func__);
        return DISPLAY_NULL_PTR;
    }
    if (devId != DEV_ID) {
        HDF_LOGE("%s: devId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    if (layerId != LAYER_ID) {
        HDF_LOGE("%s: layerId invalid", __func__);
        return DISPLAY_FAILURE;
    }
    struct LayerPrivate *priv = GetLayerInstance();
    if (priv->fd < 0) {
        HDF_LOGE("%s: fd invalid", __func__);
        return DISPLAY_FAILURE;
    }
    buffer->fenceId = 0;
    buffer->width = priv->width;
    buffer->height = priv->height;
    buffer->pixFormat = priv->pixFmt;
    buffer->pitch = priv->pitch;
    buffer->data.virAddr = malloc(priv->fbSize);
    if (buffer->data.virAddr == NULL) {
        HDF_LOGE("%s: malloc failure", __func__);
        return DISPLAY_FAILURE;
    }
    priv->layerAddr = buffer->data.virAddr;
    (void)memset_s(buffer->data.virAddr, priv->fbSize, 0x00, priv->fbSize);
    HDF_LOGD("%s: fenceId = %d, width = %d, height = %d, pixFormat = %d, pitch = %d", __func__, buffer->fenceId,
        buffer->width, buffer->height, buffer->pixFormat, buffer->pitch);
    return DISPLAY_SUCCESS;
}

int32_t LayerInitialize(LayerFuncs **funcs)
{
    if (funcs == NULL) {
        HDF_LOGE("%s: funcs is null", __func__);
        return DISPLAY_NULL_PTR;
    }
    LayerFuncs *lFuncs = (LayerFuncs *)malloc(sizeof(LayerFuncs));
    if (lFuncs == NULL) {
        HDF_LOGE("%s: lFuncs is null", __func__);
        return DISPLAY_NULL_PTR;
    }
    (void)memset_s(lFuncs, sizeof(LayerFuncs), 0, sizeof(LayerFuncs));
    lFuncs->InitDisplay = InitDisplay;
    lFuncs->DeinitDisplay = DeinitDisplay;
    lFuncs->GetDisplayInfo = GetDisplayInfo;
    lFuncs->CreateLayer = CreateLayer;
    lFuncs->CloseLayer = CloseLayer;
    lFuncs->Flush = Flush;
    lFuncs->GetLayerBuffer = GetLayerBuffer;
    *funcs = lFuncs;
    HDF_LOGI("%s: success", __func__);
    return DISPLAY_SUCCESS;
}

int32_t LayerUninitialize(LayerFuncs *funcs)
{
    if (funcs == NULL) {
        HDF_LOGE("%s: funcs is null", __func__);
        return DISPLAY_NULL_PTR;
    }
    free(funcs);
    HDF_LOGI("%s: layer uninitialize success", __func__);
    return DISPLAY_SUCCESS;
}
