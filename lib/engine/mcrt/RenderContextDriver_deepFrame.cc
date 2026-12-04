// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

#include "RenderContextDriver.h"

#include <arras4_log/Logger.h> // ARRAS_LOG_INFO
#include <moonray/rendering/rndr/RenderContext.h>
#include <moonray/rendering/rndr/RenderOutputDriver.h>
#include <scene_rdl2/scene/rdl2/SceneContext.h>
#include <scene_rdl2/scene/rdl2/SceneVariables.h>

#include <algorithm>
#include <chrono>
#include <sstream>

namespace {

// Small enough that a 1080p band of full deep stays a few MiB, far below the message and chunking limits.
constexpr uint32_t sDeepBandRows = 64;

// How long one onIdle() call may spend sending bands. Messages, a stop among them, are only handled between
// calls, so this bounds how late a stop is seen.
constexpr double sDeepSliceSeconds = 0.05;

double
nowSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

mcrt::DeepFrame::Window
toWindow(const scene_rdl2::math::HalfOpenViewport& v)
{
    mcrt::DeepFrame::Window w;
    w.mMinX = v.min().x;
    w.mMinY = v.min().y;
    w.mMaxX = v.max().x - 1;
    w.mMaxY = v.max().y - 1;
    return w;
}

} // namespace

namespace mcrt_computation {

bool
RenderContextDriver::startDeepFrame()
{
    const moonray::rndr::RenderOutputDriver* rod = mRenderContext->getRenderOutputDriver();
    if (!rod || !rod->requiresDeepBuffer()) {
        return false;
    }

    DeepFrameTransfer& t = mDeepFrame;
    t = DeepFrameTransfer();
    t.mActive = true;
    t.mSyncId = mSyncId;
    t.mStartTime = nowSeconds();

    std::vector<std::string> names;
    if (!rod->getDeepOutputs(t.mAovs, names)) {
        return true; // sent as a frame without deep
    }
    t.mResolvedSampleSize = mRenderContext->getDeepResolvedSampleSize(t.mAovs);
    if (t.mResolvedSampleSize == 0 || names.size() + 3 != t.mResolvedSampleSize) {
        ARRAS_LOG_ERROR(std::string("DeepFrame: the deep outputs' channels do not match the deep buffer; no deep is sent"));
        t.mResolvedSampleSize = 0;
        return true;
    }

    // The A of a deep alpha output would repeat the sample's own A, premultiplied once more.
    t.mChannelNames = {"Z", "ZBack", "A"};
    for (const std::string& name : names) {
        t.mKeepChannel.push_back(name != "A");
        if (name != "A") {
            t.mChannelNames.push_back(name);
        }
    }

    mRenderContext->fillPixelSampleCountBuffer(t.mSamplesCount);
    const scene_rdl2::rdl2::SceneVariables& vars = mRenderContext->getSceneContext().getSceneVariables();
    t.mAperture = toWindow(vars.getRezedApertureWindow());
    t.mRegion = toWindow(vars.getRezedRegionWindow());
    t.mBandCount = (t.mSamplesCount.getHeight() + sDeepBandRows - 1) / sDeepBandRows;
    return true;
}

void
RenderContextDriver::endDeepFrame()
{
    mDeepFrame = DeepFrameTransfer();
    if (mRenderContext && mRenderContext->isFrameRendering()) {
        mRenderContext->stopFrame();
    }
}

bool
RenderContextDriver::sendDeepFrameBands(const DeepFrameSendCallBack& callBackSend)
{
    DeepFrameTransfer& t = mDeepFrame;
    if (!t.mActive) {
        return false;
    }

    if (haveUpdates() || !mRenderContext || !mRenderContext->isFrameRendering() || mSyncId != t.mSyncId) {
        std::ostringstream ostr;
        ostr << "DeepFrame " << t.mSyncId << ": stopped after " << t.mNextBand << " of " << t.mBandCount << " bands";
        ARRAS_LOG_INFO(ostr.str());
        endDeepFrame();
        return false;
    }

    const uint32_t width = t.mSamplesCount.getWidth();
    const uint32_t height = t.mSamplesCount.getHeight();
    const size_t keptSize = t.mChannelNames.size();
    const double sliceStart = nowSeconds();

    do {
        mcrt::DeepFrame::Ptr msg = std::make_shared<mcrt::DeepFrame>();
        msg->mFrameId = t.mSyncId;
        msg->mWidth = width;
        msg->mHeight = height;
        msg->mAperture = t.mAperture;
        msg->mRegion = t.mRegion;
        msg->mChannelNames = t.mChannelNames;
        msg->mBandIndex = t.mNextBand;
        msg->mBandCount = t.mBandCount;

        if (t.mBandCount) {
            msg->mRowBegin = t.mNextBand * sDeepBandRows;
            msg->mRowEnd = std::min(height, msg->mRowBegin + sDeepBandRows);
            std::vector<float> resolved;
            mRenderContext->resolveDeepRows(msg->mRowBegin, msg->mRowEnd, t.mAovs, t.mSamplesCount,
                                            msg->mCounts, resolved);
            if (keptSize == t.mResolvedSampleSize) {
                msg->mSamples = std::move(resolved);
            } else {
                const size_t samples = resolved.size() / t.mResolvedSampleSize;
                msg->mSamples.reserve(samples * keptSize);
                for (size_t s = 0; s < samples; ++s) {
                    const float* in = resolved.data() + s * t.mResolvedSampleSize;
                    msg->mSamples.insert(msg->mSamples.end(), in, in + 3);
                    for (size_t c = 0; c < t.mKeepChannel.size(); ++c) {
                        if (t.mKeepChannel[c]) {
                            msg->mSamples.push_back(in[3 + c]);
                        }
                    }
                }
            }
        }

        t.mBytesSent += msg->serializedLength();
        callBackSend(msg, mSource);
        ++t.mNextBand;
    } while (t.mNextBand < t.mBandCount && nowSeconds() - sliceStart < sDeepSliceSeconds);

    if (t.mNextBand < t.mBandCount) {
        return true;
    }

    std::ostringstream ostr;
    ostr << "DeepFrame " << t.mSyncId << ": " << width << "x" << height << " in " << t.mBandCount << " bands, "
         << t.mBytesSent << " bytes, " << nowSeconds() - t.mStartTime << " s";
    ARRAS_LOG_INFO(ostr.str());
    endDeepFrame();
    return false;
}

} // namespace mcrt_computation
