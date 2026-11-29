// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "VenusOMX"

#include "venus-encoder.h"

#include <media/hardware/HardwareAPI.h>
#include <nativebase/nativebase.h>
#include <android/hardware_buffer.h>
#include <vndk/window.h>
#include <poll.h>
#include <unistd.h>
#include <media/stagefright/foundation/ALooper.h>
#include <media/stagefright/foundation/ColorUtils.h>
#include <media/stagefright/omx/SoftVideoEncoderOMXComponent.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstring>
#include <mutex>

namespace android {
namespace {

constexpr char kName[] = "OMX.venus.video.encoder.avc";
constexpr char kRole[] = "video_encoder.avc";
constexpr OMX_INDEXTYPE kDescribeColorAspects =
        static_cast<OMX_INDEXTYPE>(OMX_IndexVendorStartUnused + 0x100);

bool isRgb(uint32_t format) {
    return format == HAL_PIXEL_FORMAT_RGBA_8888 || format == HAL_PIXEL_FORMAT_RGBX_8888 ||
           format == HAL_PIXEL_FORMAT_BGRA_8888;
}

constexpr CodecProfileLevel kProfiles[] = {
    {OMX_VIDEO_AVCProfileBaseline, OMX_VIDEO_AVCLevel52},
    {OMX_VIDEO_AVCProfileMain, OMX_VIDEO_AVCLevel52},
    {OMX_VIDEO_AVCProfileHigh, OMX_VIDEO_AVCLevel52},
};

struct AvcLevel {
    OMX_VIDEO_AVCLEVELTYPE omx;
    uint32_t idc;
};

constexpr AvcLevel kLevels[] = {
    {OMX_VIDEO_AVCLevel1, 10}, {OMX_VIDEO_AVCLevel11, 11},
    {OMX_VIDEO_AVCLevel12, 12}, {OMX_VIDEO_AVCLevel13, 13},
    {OMX_VIDEO_AVCLevel2, 20}, {OMX_VIDEO_AVCLevel21, 21},
    {OMX_VIDEO_AVCLevel22, 22}, {OMX_VIDEO_AVCLevel3, 30},
    {OMX_VIDEO_AVCLevel31, 31}, {OMX_VIDEO_AVCLevel32, 32},
    {OMX_VIDEO_AVCLevel4, 40}, {OMX_VIDEO_AVCLevel41, 41},
    {OMX_VIDEO_AVCLevel42, 42}, {OMX_VIDEO_AVCLevel5, 50},
    {OMX_VIDEO_AVCLevel51, 51}, {OMX_VIDEO_AVCLevel52, 52},
};

uint32_t profileIdc(OMX_VIDEO_AVCPROFILETYPE profile) {
    switch (profile) {
        case OMX_VIDEO_AVCProfileBaseline: return 66;
        case OMX_VIDEO_AVCProfileMain: return 77;
        case OMX_VIDEO_AVCProfileHigh: return 100;
        default: return 0;
    }
}

template <class T> OMX_ERRORTYPE checkOutputParam(T* param) {
    if (!param || !isValidOMXParam(param)) return OMX_ErrorBadParameter;
    return param->nPortIndex == 1 ? OMX_ErrorNone : OMX_ErrorBadPortIndex;
}

class VenusOMX final : public SoftVideoEncoderOMXComponent {
public:
    VenusOMX(const OMX_CALLBACKTYPE* callbacks, OMX_PTR appData, OMX_COMPONENTTYPE** component)
        : SoftVideoEncoderOMXComponent(kName, kRole, OMX_VIDEO_CodingAVC, kProfiles,
                                      sizeof(kProfiles) / sizeof(kProfiles[0]), 176, 144,
                                      callbacks, appData, component) {
        initPorts(4, 4, 128 * 1024, "video/avc", 2);
    }

private:
    venus::Encoder encoder_;
    OMX_VIDEO_AVCPROFILETYPE profile_ = OMX_VIDEO_AVCProfileBaseline;
    uint32_t level_ = 0;
    uint32_t gopFrames_ = 30;
    bool constantBitrate_ = false;
    std::mutex colorLock_;
    bool fullRange_ = false;
    bool rangeLocked_ = false;
    int stride_ = 176;
    int sliceHeight_ = 144;
    std::vector<uint8_t> planar_;
    std::vector<venus::Packet> packets_;
    size_t packetIndex_ = 0;
    unsigned surfaceFrameCount_ = 0;
    bool started_ = false;
    bool failed_ = false;
    bool inputEos_ = false;
    bool outputEos_ = false;
    int64_t eosTimeUs_ = 0;

    // SimpleSoftOMXComponent dispatches SetConfig on a binder thread, independently of
    // its buffer looper. Only the looper touches the device or changes the running session.
    std::atomic<uint32_t> runtimeBitrate_{0};
    std::atomic<bool> requestIDR_{false};
    uint32_t appliedBitrate_ = 0;

    venus::Config config() const {
        venus::Config config;
        config.width = mWidth;
        config.height = mHeight;
        config.fps = (mFramerate + 32768) >> 16;
        config.bitrate = runtimeBitrate_.load();
        if (!config.bitrate) config.bitrate = mBitrate;
        config.constantBitrate = constantBitrate_;
        config.gopFrames = gopFrames_;
        config.profile = profileIdc(profile_);
        config.level = level_;
        // A timed input Surface can submit 60 frames/s even when CameraX
        // configures rate control for 30. Signal enough decoder capacity for
        // that supported cadence without changing firmware rate control or GOP.
        if (!level_ && (mInputDataIsMeta || mColorFormat == OMX_COLOR_FormatAndroidOpaque)) {
            auto peak = config;
            peak.fps = std::max(peak.fps, 60u);
            config.level = venus::minimumLevel(peak);
        }
        return config;
    }

    OMX_ERRORTYPE internalGetParameter(OMX_INDEXTYPE index, OMX_PTR param) override {
        // Waydroid customizes the software video encoder getter to recompute a raw
        // frame size. The stored definition contains our actual metadata/padded size.
        if (index == OMX_IndexParamPortDefinition)
            return SimpleSoftOMXComponent::internalGetParameter(index, param);
        if (index == OMX_IndexParamVideoAvc) {
            auto* avc = static_cast<OMX_VIDEO_PARAM_AVCTYPE*>(param);
            OMX_ERRORTYPE err = checkOutputParam(avc);
            if (err != OMX_ErrorNone) return err;
            auto cfg = config();
            uint32_t idc = cfg.level ? cfg.level : venus::minimumLevel(cfg);
            for (const auto& level : kLevels) {
                if (level.idc == idc) {
                    avc->eLevel = level.omx;
                    avc->eProfile = profile_;
                    avc->bUseHadamard = OMX_TRUE;
                    avc->bFrameMBsOnly = OMX_TRUE;
                    avc->nRefFrames = 1;
                    avc->nPFrames = gopFrames_ - 1;
                    avc->nBFrames = 0;
                    avc->nAllowedPictureTypes = OMX_VIDEO_PictureTypeI | OMX_VIDEO_PictureTypeP;
                    avc->eLoopFilterMode = OMX_VIDEO_AVCLoopFilterEnable;
                    return OMX_ErrorNone;
                }
            }
            return OMX_ErrorUnsupportedSetting;
        }
        if (index == OMX_IndexParamVideoBitrate) {
            auto* rate = static_cast<OMX_VIDEO_PARAM_BITRATETYPE*>(param);
            OMX_ERRORTYPE err = checkOutputParam(rate);
            if (err != OMX_ErrorNone) return err;
            rate->eControlRate = constantBitrate_ ? OMX_Video_ControlRateConstant
                                                  : OMX_Video_ControlRateVariable;
            rate->nTargetBitrate = config().bitrate;
            return OMX_ErrorNone;
        }
        if (index == OMX_IndexParamVideoPortFormat) {
            auto* format = static_cast<OMX_VIDEO_PARAM_PORTFORMATTYPE*>(param);
            if (!format || !isValidOMXParam(format)) return OMX_ErrorBadParameter;
            if (format->nPortIndex == kOutputPortIndex && format->nIndex > 0)
                return OMX_ErrorNoMore;
        }
        return SoftVideoEncoderOMXComponent::internalGetParameter(index, param);
    }

    OMX_ERRORTYPE internalSetParameter(OMX_INDEXTYPE index, OMX_PTR param) override {
        if (index == OMX_IndexParamVideoAvc) {
            auto* avc = static_cast<const OMX_VIDEO_PARAM_AVCTYPE*>(param);
            OMX_ERRORTYPE err = checkOutputParam(avc);
            if (err != OMX_ErrorNone) return err;
            if (!profileIdc(avc->eProfile) || avc->nBFrames ||
                avc->nPFrames >= 65535)
                return OMX_ErrorUnsupportedSetting;
            for (const auto& level : kLevels) {
                if (level.omx == avc->eLevel) {
                    profile_ = avc->eProfile;
                    level_ = level.idc;
                    gopFrames_ = avc->nPFrames + 1;
                    return OMX_ErrorNone;
                }
            }
            return OMX_ErrorUnsupportedSetting;
        }
        if (index == OMX_IndexParamVideoBitrate) {
            auto* rate = static_cast<const OMX_VIDEO_PARAM_BITRATETYPE*>(param);
            OMX_ERRORTYPE err = checkOutputParam(rate);
            if (err != OMX_ErrorNone) return err;
            if (!rate->nTargetBitrate || (rate->eControlRate != OMX_Video_ControlRateVariable &&
                                          rate->eControlRate != OMX_Video_ControlRateConstant))
                return OMX_ErrorUnsupportedSetting;
            mBitrate = rate->nTargetBitrate;
            editPortInfo(kOutputPortIndex)->mDef.format.video.nBitrate = mBitrate;
            runtimeBitrate_ = 0;
            constantBitrate_ = rate->eControlRate == OMX_Video_ControlRateConstant;
            return OMX_ErrorNone;
        }

        OMX_PARAM_PORTDEFINITIONTYPE adjusted;
        if (index == OMX_IndexParamPortDefinition) {
            auto* def = static_cast<const OMX_PARAM_PORTDEFINITIONTYPE*>(param);
            if (!def || !isValidOMXParam(def)) return OMX_ErrorBadParameter;
            if (def->nPortIndex == kInputPortIndex) {
                const auto& video = def->format.video;
                if (!video.nFrameWidth || !video.nFrameHeight ||
                    video.nFrameWidth > 4096 || video.nFrameHeight > 4096 ||
                    ((video.nFrameWidth | video.nFrameHeight) & 1) ||
                    video.xFramerate < (1U << 15) || video.xFramerate > (60U << 16))
                    return OMX_ErrorUnsupportedSetting;
                int stride = video.nStride ? video.nStride : static_cast<int>(video.nFrameWidth);
                uint32_t rows = video.nSliceHeight ? video.nSliceHeight : video.nFrameHeight;
                if (stride < static_cast<int>(video.nFrameWidth) || rows < video.nFrameHeight ||
                    stride > 8192 || rows > 8192 || ((stride | rows) & 1))
                    return OMX_ErrorUnsupportedSetting;

                adjusted = *def;
                if (video.eColorFormat == OMX_COLOR_FormatAndroidOpaque) {
                    // OMXNodeInstance allocates sizeof(VideoNativeMetadata) for every
                    // Surface input regardless of the raw image size sent by ACodec.
                    adjusted.nBufferSize = 0;
                }
                OMX_ERRORTYPE err = SoftVideoEncoderOMXComponent::internalSetParameter(
                    index, &adjusted);
                if (err != OMX_ErrorNone) return err;
                stride_ = stride;
                sliceHeight_ = rows;
                updateInputLayout();
                return OMX_ErrorNone;
            }
        }
        OMX_ERRORTYPE err = SoftVideoEncoderOMXComponent::internalSetParameter(index, param);
        if (err == OMX_ErrorNone) updateInputLayout();
        return err;
    }

    void updateInputLayout() {
        if (mColorFormat == OMX_COLOR_FormatAndroidOpaque) return;
        auto& def = editPortInfo(kInputPortIndex)->mDef;
        def.format.video.nStride = stride_;
        def.format.video.nSliceHeight = sliceHeight_;
        def.nBufferSize = std::max(def.nBufferSize, static_cast<OMX_U32>(stride_ * sliceHeight_ * 3 / 2));
    }

    OMX_ERRORTYPE getExtensionIndex(const char* name, OMX_INDEXTYPE* index) override {
        if (!std::strcmp(name, "OMX.google.android.index.describeColorAspects")) {
            *index = kDescribeColorAspects;
            return OMX_ErrorNone;
        }
        return SoftVideoEncoderOMXComponent::getExtensionIndex(name, index);
    }

    OMX_ERRORTYPE getConfig(OMX_INDEXTYPE index, OMX_PTR param) override {
        if (index != kDescribeColorAspects)
            return SoftVideoEncoderOMXComponent::getConfig(index, param);
        auto* color = static_cast<DescribeColorAspectsParams*>(param);
        if (!color || !isValidOMXParam(color)) return OMX_ErrorBadParameter;
        if (color->nPortIndex != kInputPortIndex) return OMX_ErrorBadPortIndex;
        if (color->bRequestingDataSpace) return OMX_ErrorUnsupportedSetting;
        if (!color->bDataSpaceChanged) {
            // Normal queries describe the AVC bitstream. Venus emits no video_signal_type
            // VUI. Android separately asks for the container values when a Surface changes.
            color->sAspects = {};
            return OMX_ErrorNone;
        }
        auto dataspace = static_cast<android_dataspace>(color->nDataSpace);
        if (ColorUtils::convertDataSpaceToV0(dataspace) && dataspace != HAL_DATASPACE_UNKNOWN) {
            int32_t range, standard, transfer;
            ColorUtils::getColorConfigFromDataSpace(dataspace, &range, &standard, &transfer);
            ColorAspects actual{};
            ColorUtils::convertPlatformColorAspectsToCodecAspects(range, standard, transfer, actual);
            if (actual.mPrimaries) color->sAspects.mPrimaries = actual.mPrimaries;
            if (actual.mTransfer) color->sAspects.mTransfer = actual.mTransfer;
            if (actual.mRange) color->sAspects.mRange = actual.mRange;
            if (actual.mMatrixCoeffs) color->sAspects.mMatrixCoeffs = actual.mMatrixCoeffs;
        }
        if (isRgb(color->nPixelFormat)) {
            // The platform RGB converter computes studio-range YCbCr with BT.601
            // coefficients. The RGB primaries and transfer function are preserved.
            color->sAspects.mRange = ColorAspects::RangeLimited;
            color->sAspects.mMatrixCoeffs = ColorAspects::MatrixBT601_6;
        }
        return OMX_ErrorNone;
    }

    OMX_ERRORTYPE internalSetConfig(OMX_INDEXTYPE index, OMX_PTR param, bool* frameConfig) override {
        if (index == kDescribeColorAspects) {
            auto* color = static_cast<const DescribeColorAspectsParams*>(param);
            if (!color || !isValidOMXParam(color)) return OMX_ErrorBadParameter;
            if (color->nPortIndex != kInputPortIndex) return OMX_ErrorBadPortIndex;
            std::lock_guard<std::mutex> lock(colorLock_);
            bool full = color->sAspects.mRange == ColorAspects::RangeFull;
            if (rangeLocked_ && full != fullRange_) return OMX_ErrorUnsupportedSetting;
            fullRange_ = full;
            return OMX_ErrorNone;
        }
        if (index == OMX_IndexConfigVideoBitrate) {
            auto* rate = static_cast<const OMX_VIDEO_CONFIG_BITRATETYPE*>(param);
            OMX_ERRORTYPE err = checkOutputParam(rate);
            if (err != OMX_ErrorNone) return err;
            if (!rate->nEncodeBitrate) return OMX_ErrorUnsupportedSetting;
            runtimeBitrate_ = rate->nEncodeBitrate;
            return OMX_ErrorNone;
        }
        if (index == OMX_IndexConfigVideoIntraVOPRefresh) {
            auto* refresh = static_cast<const OMX_CONFIG_INTRAREFRESHVOPTYPE*>(param);
            OMX_ERRORTYPE err = checkOutputParam(refresh);
            if (err != OMX_ErrorNone) return err;
            if (refresh->IntraRefreshVOP) requestIDR_ = true;
            return OMX_ErrorNone;
        }
        return SimpleSoftOMXComponent::internalSetConfig(index, param, frameConfig);
    }

    // AHardwareBuffer_lockPlanes reports channels in Y, Cb, Cr order even when the
    // allocation is physically YV12 or NV21. The mapper owns its actual row strides.
    bool mappedFrame(const AHardwareBuffer_Planes& planes, int format, venus::Frame& frame) {
        if (planes.planeCount != 1 && planes.planeCount != 3) return false;
        for (uint32_t i = 0; i < planes.planeCount; ++i) {
            if (!planes.planes[i].data || planes.planes[i].rowStride > INT_MAX) return false;
            frame.plane[i] = static_cast<const uint8_t*>(planes.planes[i].data);
            frame.stride[i] = static_cast<int>(planes.planes[i].rowStride);
        }
        if (planes.planeCount == 1) {
            if (!isRgb(format) || planes.planes[0].pixelStride != 4) return false;
            frame.layout = format == HAL_PIXEL_FORMAT_BGRA_8888 ? venus::Layout::BGRA : venus::Layout::RGBA;
            return true;
        }
        if (planes.planes[0].pixelStride != 1 ||
            planes.planes[1].pixelStride != planes.planes[2].pixelStride) return false;
        if (planes.planes[1].pixelStride == 1) {
            frame.layout = venus::Layout::I420;
            return true;
        }
        if (planes.planes[1].pixelStride != 2 || frame.stride[1] != frame.stride[2]) return false;
        uintptr_t u = reinterpret_cast<uintptr_t>(frame.plane[1]);
        uintptr_t v = reinterpret_cast<uintptr_t>(frame.plane[2]);
        if (v == u + 1) {
            frame.layout = venus::Layout::NV12;
        } else if (u == v + 1) {
            frame.layout = venus::Layout::NV21;
            frame.plane[1] = frame.plane[2];
        } else {
            return false;
        }
        return true;
    }

    OMX_ERRORTYPE submit(const venus::Frame& frame, int64_t pts, bool rgb) {
        if (!started_) {
            auto cfg = config();
            {
                std::lock_guard<std::mutex> lock(colorLock_);
                if (rgb) fullRange_ = false;
                cfg.fullRange = fullRange_;
                rangeLocked_ = true;
            }
            if (!encoder_.start(cfg)) return OMX_ErrorHardware;
            appliedBitrate_ = cfg.bitrate;
            started_ = true;
        }
        uint32_t bitrate = runtimeBitrate_.load();
        if (bitrate && bitrate != appliedBitrate_) {
            if (!encoder_.setBitrate(bitrate)) return OMX_ErrorHardware;
            appliedBitrate_ = bitrate;
        }
        if (requestIDR_.exchange(false) && !encoder_.requestIDR()) return OMX_ErrorHardware;
        return encoder_.encode(frame, pts, packets_) ? OMX_ErrorNone : OMX_ErrorHardware;
    }

    OMX_ERRORTYPE encodeSurface(const OMX_BUFFERHEADERTYPE& input) {
        if (input.nOffset || input.nFilledLen < sizeof(VideoNativeMetadata))
            return OMX_ErrorBadParameter;
        auto* meta = reinterpret_cast<VideoNativeMetadata*>(input.pBuffer);
        if (meta->eType != kMetadataBufferTypeANWBuffer || !meta->pBuffer ||
            !meta->pBuffer->handle || meta->pBuffer->width < mWidth ||
            meta->pBuffer->height < mHeight)
            return OMX_ErrorBadParameter;
        auto start = std::chrono::steady_clock::now();
        // Consume the acquire fence once. Both the direct mapping and the platform
        // converter below may then lock this buffer without sharing ownership of an fd.
        if (meta->nFenceFd >= 0) {
            pollfd fence{meta->nFenceFd, POLLIN, 0};
            if (TEMP_FAILURE_RETRY(poll(&fence, 1, kFenceTimeoutMs)) != 1 ||
                !(fence.revents & POLLIN)) return OMX_ErrorHardware;
            close(meta->nFenceFd);
            meta->nFenceFd = -1;
        }
        ANativeWindowBuffer* native = meta->pBuffer;
        auto* buffer = ANativeWindowBuffer_getHardwareBuffer(native);
        AHardwareBuffer_Planes planes{};
        ARect rect{0, 0, mWidth, mHeight};
        bool locked = AHardwareBuffer_lockPlanes(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
                                                 -1, &rect, &planes) == 0;
        venus::Frame frame{};
        bool direct = locked && mappedFrame(planes, native->format, frame);
        if (locked && !direct) {
            if (AHardwareBuffer_unlock(buffer, nullptr) != 0) return OMX_ErrorHardware;
        }
        if (!direct) {
            // Older gralloc implementations expose some YUV buffers only through the
            // legacy lock operation. The image converter also handles unusual chroma steps.
            if (native->format != HAL_PIXEL_FORMAT_YCbCr_420_888 && native->stride < mWidth)
                return OMX_ErrorBadParameter;
            planar_.resize(mWidth * mHeight * 3 / 2);
            auto* y = extractGraphicBuffer(planar_.data(), planar_.size(), input.pBuffer,
                                           input.nFilledLen, mWidth, mHeight);
            if (!y) return OMX_ErrorUnsupportedSetting;
            size_t ySize = mWidth * mHeight;
            frame = {venus::Layout::I420, {y, y + ySize, y + ySize * 5 / 4},
                     {mWidth, mWidth / 2, mWidth / 2}};
        }
        auto mapped = std::chrono::steady_clock::now();
        auto err = submit(frame, input.nTimeStamp, isRgb(native->format));
        if (direct && AHardwareBuffer_unlock(buffer, nullptr) != 0) err = OMX_ErrorHardware;
        if (surfaceFrameCount_ < 2) {
            using Us = std::chrono::microseconds;
            ALOGI("Surface %dx%d format=%#x planes=%u chromaStep=%u strides=%d/%d/%d "
                  "direct=%d map_us=%lld submit_us=%lld", mWidth, mHeight, native->format,
                  planes.planeCount, planes.planes[1].pixelStride, frame.stride[0], frame.stride[1],
                  frame.stride[2], direct, (long long)std::chrono::duration_cast<Us>(mapped - start).count(),
                  (long long)std::chrono::duration_cast<Us>(std::chrono::steady_clock::now() - mapped).count());
            ++surfaceFrameCount_;
        }
        return err;
    }

    OMX_ERRORTYPE encodeFrame(const OMX_BUFFERHEADERTYPE& input) {
        if (!input.pBuffer || input.nOffset > input.nAllocLen ||
            input.nFilledLen > input.nAllocLen - input.nOffset)
            return OMX_ErrorBadParameter;
        if (mInputDataIsMeta) return encodeSurface(input);
        size_t ySize = static_cast<size_t>(stride_) * sliceHeight_;
        if (input.nFilledLen < ySize * 3 / 2) return OMX_ErrorBadParameter;
        const uint8_t* y = input.pBuffer + input.nOffset;
        venus::Frame frame{venus::Layout::I420, {y, y + ySize, y + ySize * 5 / 4},
                           {stride_, stride_ / 2, stride_ / 2}};
        if (mColorFormat == OMX_COLOR_FormatYUV420SemiPlanar) {
            frame.layout = venus::Layout::NV12;
            frame.stride[1] = stride_;
        } else if (mColorFormat != OMX_COLOR_FormatYUV420Planar) {
            return OMX_ErrorUnsupportedSetting;
        }
        return submit(frame, input.nTimeStamp, false);
    }

    void fail(OMX_ERRORTYPE err) {
        failed_ = true;
        ALOGE("encoding failed (%#x): %s", err, encoder_.error().c_str());
        encoder_.reset();
        notify(OMX_EventError, err, 0, nullptr);
    }

    void onQueueFilled(OMX_U32) override {
        auto& inputs = getPortQueue(kInputPortIndex);
        auto& outputs = getPortQueue(kOutputPortIndex);
        while (!failed_ && !outputEos_ && !outputs.empty()) {
            if (packetIndex_ < packets_.size() || inputEos_) {
                auto* info = *outputs.begin();
                auto* out = info->mHeader;
                out->nOffset = 0;
                out->nFilledLen = 0;
                out->nFlags = OMX_BUFFERFLAG_ENDOFFRAME;
                if (packetIndex_ < packets_.size()) {
                    const auto& packet = packets_[packetIndex_++];
                    if (packet.data.size() > out->nAllocLen || !out->pBuffer) {
                        fail(OMX_ErrorOverflow);
                        return;
                    }
                    std::memcpy(out->pBuffer, packet.data.data(), packet.data.size());
                    out->nFilledLen = packet.data.size();
                    out->nTimeStamp = packet.ptsUs;
                    if (packet.codecConfig) out->nFlags |= OMX_BUFFERFLAG_CODECCONFIG;
                    if (packet.keyFrame && !packet.codecConfig) out->nFlags |= OMX_BUFFERFLAG_SYNCFRAME;
                    if (packetIndex_ == packets_.size()) {
                        packets_.clear();
                        packetIndex_ = 0;
                    }
                } else {
                    out->nTimeStamp = eosTimeUs_;
                    out->nFlags |= OMX_BUFFERFLAG_EOS;
                    outputEos_ = true;
                }
                outputs.erase(outputs.begin());
                info->mOwnedByUs = false;
                notifyFillBufferDone(out);
                continue;
            }
            if (inputs.empty()) return;
            auto* info = *inputs.begin();
            auto* in = info->mHeader;
            OMX_ERRORTYPE err = in->nFilledLen ? encodeFrame(*in) : OMX_ErrorNone;
            if (err == OMX_ErrorNone && (in->nFlags & OMX_BUFFERFLAG_EOS)) {
                eosTimeUs_ = in->nTimeStamp;
                if (started_ && !encoder_.finish(packets_)) err = OMX_ErrorHardware;
                inputEos_ = true;
            }
            inputs.erase(inputs.begin());
            info->mOwnedByUs = false;
            notifyEmptyBufferDone(in);
            if (err != OMX_ErrorNone) fail(err);
        }
    }

    void onPortFlushCompleted(OMX_U32) override { resetStream(); }

    void onReset() override {
        resetStream();
        level_ = 0;
        runtimeBitrate_ = 0;
        std::lock_guard<std::mutex> lock(colorLock_);
        fullRange_ = false;
    }

    void resetStream() {
        encoder_.reset();
        surfaceFrameCount_ = 0;
        started_ = failed_ = inputEos_ = outputEos_ = false;
        requestIDR_ = false;
        packets_.clear();
        packetIndex_ = 0;
        std::lock_guard<std::mutex> lock(colorLock_);
        rangeLocked_ = false;
    }
};

class VenusPlugin final : public OMXPluginBase {
    OMX_ERRORTYPE makeComponentInstance(const char* name, const OMX_CALLBACKTYPE* callbacks,
                                        OMX_PTR appData, OMX_COMPONENTTYPE** component) override {
        if (!name || !callbacks || !component) return OMX_ErrorBadParameter;
        *component = nullptr;
        if (std::strcmp(name, kName)) return OMX_ErrorInvalidComponentName;
        auto* codec = new VenusOMX(callbacks, appData, component);
        codec->incStrong(this);
        OMX_ERRORTYPE err = codec->initCheck();
        if (err != OMX_ErrorNone) {
            codec->prepareForDestruction();
            codec->decStrong(this);
            *component = nullptr;
        }
        return err;
    }

    OMX_ERRORTYPE destroyComponentInstance(OMX_COMPONENTTYPE* component) override {
        if (!component || !component->pComponentPrivate) return OMX_ErrorBadParameter;
        auto* codec = static_cast<SoftOMXComponent*>(component->pComponentPrivate);
        codec->prepareForDestruction();
        codec->decStrong(this);
        return OMX_ErrorNone;
    }

    OMX_ERRORTYPE enumerateComponents(OMX_STRING name, size_t size, OMX_U32 index) override {
        if (index) return OMX_ErrorNoMore;
        if (!name || size < sizeof(kName)) return OMX_ErrorBadParameter;
        std::memcpy(name, kName, sizeof(kName));
        return OMX_ErrorNone;
    }

    OMX_ERRORTYPE getRolesOfComponent(const char* name, Vector<String8>* roles) override {
        if (!name || !roles) return OMX_ErrorBadParameter;
        if (std::strcmp(name, kName)) return OMX_ErrorInvalidComponentName;
        roles->clear();
        return roles->add(String8(kRole)) < 0 ? OMX_ErrorInsufficientResources : OMX_ErrorNone;
    }
};

} // namespace

extern "C" __attribute__((visibility("default"))) OMXPluginBase* createOMXPlugin() {
    return new VenusPlugin;
}

extern "C" __attribute__((visibility("default"))) void destroyOMXPlugin(OMXPluginBase* plugin) {
    delete plugin;
}

} // namespace android
