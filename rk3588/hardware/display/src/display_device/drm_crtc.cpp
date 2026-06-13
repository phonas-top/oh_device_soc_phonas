/*
 * Copyright (c) 2021-2023 Huawei Device Co., Ltd.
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

#include "drm_crtc.h"
#include "display_common.h"
#include "drm_device.h"

namespace OHOS {
namespace HDI {
namespace DISPLAY {
DrmCrtc::DrmCrtc(drmModeCrtcPtr c, uint32_t pipe) : mId(c->crtc_id), mPipe(pipe), mPlaneMask(0)
{
}

int32_t DrmCrtc::Init(DrmDevice &drmDevice)
{
    DISPLAY_LOGD();
    int32_t ret;
    DrmProperty prop;
    ret = drmDevice.GetCrtcProperty(*this, PROP_MODEID, prop);
    mModePropId = prop.propId;
    DISPLAY_CHK_RETURN((ret != DISPLAY_SUCCESS), DISPLAY_FAILURE, DISPLAY_LOGE("can not get mode prop id"));

    ret = drmDevice.GetCrtcProperty(*this, PROP_OUTFENCE, prop);
    DISPLAY_CHK_RETURN((ret != DISPLAY_SUCCESS), DISPLAY_FAILURE, DISPLAY_LOGE("cat not get out fence prop id"));
    mOutFencePropId = prop.propId;

    ret = drmDevice.GetCrtcProperty(*this, PROP_ACTIVE, prop);
    DISPLAY_CHK_RETURN((ret != DISPLAY_SUCCESS), DISPLAY_FAILURE, DISPLAY_LOGE("cat not get out fence prop id"));
    mActivePropId = prop.propId;

    // Plane mask
    mPlaneMask = 0;
    ret = drmDevice.GetCrtcProperty(*this, "PLANE_MASK", prop);
    if (ret != DISPLAY_SUCCESS) {
        DISPLAY_LOGE("Failed to get plane_mask property");
        /* 获取不到PLANE_MASK属性，说明是rk3576或者之后的芯片，只能通过possible crtc来查找crtc。
         * 由于当前使用rga合成或者gpu合成，只使用一个图层，只要找到当前启动log使用的图层就可以。
         * 如果需要使用多个图层，就需要根据possible crtc来查找。
         */
        for (auto &plane : drmDevice.GetPlanes()) {
            if (plane->GetCrtcId() == mId) {
                    mPlaneMask = plane->GetId();
                    DISPLAY_LOGE("match best plane %{public}d\n", plane->GetId());
                    break;
            }
        }
    } else {
        for (auto &drmEnum : prop.enums) {
            for (auto &plane : drmDevice.GetPlanes()) {
                if(!strncmp(drmEnum.name.c_str(), plane->GetName(), strlen(drmEnum.name.c_str()))
                    && ((prop.value & 1LLU<<drmEnum.value) > 0)) {
                    mPlaneMask |= (1<<drmEnum.value);
                    plane->SetPlaneValue(1<<drmEnum.value);
                    DISPLAY_LOGD("CHENYF get plane %{public}s mPlaneMask 0x%{public}x\n", plane->GetName(), mPlaneMask);
                    break;
                }
            }
        }
    }
    return DISPLAY_SUCCESS;
}

int32_t DrmCrtc::BindToDisplay(uint32_t id)
{
    DISPLAY_CHK_RETURN((mDisplayId != INVALIDE_DISPLAY_ID), DISPLAY_FAILURE,
        DISPLAY_LOGE("the crtc has bind to %{public}d", mDisplayId));
    mDisplayId = id;
    return DISPLAY_SUCCESS;
}

void DrmCrtc::UnBindDisplay(uint32_t id)
{
    DISPLAY_LOGD();
    if (mDisplayId == id) {
        mDisplayId = INVALIDE_DISPLAY_ID;
    } else {
        DISPLAY_LOGE("can not unbind");
    }
}

bool DrmCrtc::CanBind()
{
    return (mDisplayId == INVALIDE_DISPLAY_ID);
}

int32_t DrmCrtc::SetActivieMode(int32_t id)
{
    DISPLAY_LOGD("set activie modeid to %{public}d", id);
    DISPLAY_CHK_RETURN((id < 0), DISPLAY_PARAM_ERR, DISPLAY_LOGE("id %{public}d is invalid ", id));
    if (mActiveModeId != id) {
        mNeedModeSet = true;
    }
    mActiveModeId = id;
    return DISPLAY_SUCCESS;
}
} // namespace OHOS
} // namespace HDI
} // namespace DISPLAY
