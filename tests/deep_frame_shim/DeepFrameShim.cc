// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

// Checks the DeepFrame bands an mcrt computation sends against the deep EXR batch MoonRay writes for the same
// frame. LD_PRELOADed into execComp; not built by CMake. Build it against the installed openmoonray:
//
//   g++ -std=c++17 -shared -fPIC -O2 DeepFrameShim.cc -o libdeep_frame_shim.so \
//       -I<prefix>/include -I<prefix>/include/Imath -I<prefix>/include/OpenEXR \
//       -L<prefix>/lib -lmcrt_messages -lrendering_rndr -lOpenEXR -ldl
//
// Run the render with LD_PRELOAD=libdeep_frame_shim.so, DEEP_SHIM_LOG=<log file> and optionally
// DEEP_SHIM_DONE=<marker written after each compared frame>. The scene needs a deep RenderOutput with
// deep_format "openexr2.0": DCX masks change what the file holds, and the bands carry none.
//
// When the computation stops the frame after its last band, the shim writes every RenderOutput as batch MoonRay
// does, reads the deep file back and compares it with the bands: sample counts exactly, each channel the file
// holds as float bit for bit, each half channel after rounding the band's value to half. Rows are tried bottom-up
// and top-down and the log says which matched. A stop mid-transfer cannot be scripted from here.
#include <mcrt_messages/DeepFrame.h>
#include <moonray/rendering/rndr/RenderContext.h>
#include <moonray/rendering/rndr/RenderOutputDriver.h>
#include <scene_rdl2/common/fb_util/FbTypes.h>
#include <scene_rdl2/common/fb_util/VariablePixelBuffer.h>
#include <scene_rdl2/scene/rdl2/RenderOutput.h>

#include <ImfChannelList.h>
#include <ImfDeepFrameBuffer.h>
#include <ImfDeepScanLineInputFile.h>
#include <ImfHeader.h>
#include <half.h>

#include <dlfcn.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Band {
    uint32_t mRowBegin = 0;
    uint32_t mRowEnd = 0;
    std::vector<uint32_t> mCounts;
    std::vector<float> mSamples;
};

struct Frame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bandCount = 0;
    std::vector<std::string> names;
    std::map<uint32_t, Band> bands;
    std::chrono::steady_clock::time_point first;
    std::chrono::steady_clock::time_point last;
};

struct Reference {
    std::string path;
    double writeMs = 0.0;
};

std::mutex gMutex;
std::map<uint32_t, Frame> gFrames;
std::map<uint32_t, Reference> gReferences;
uint32_t gLastFrameId = 0;
// Written before any band of its frame was serialised; the next frame to start takes it.
bool gHavePending = false;
Reference gPending;

void
logLine(const std::string& line)
{
    const char* path = std::getenv("DEEP_SHIM_LOG");
    FILE* f = path ? std::fopen(path, "a") : stderr;
    if (!f) {
        return;
    }
    std::fprintf(f, "%s\n", line.c_str());
    if (f != stderr) {
        std::fclose(f);
    }
}

struct FileImage {
    int minX = 0, minY = 0, width = 0, height = 0;
    std::vector<unsigned> counts;
    std::vector<uint64_t> offsets;
    std::vector<std::string> names;
    std::vector<Imf::PixelType> types;
    std::vector<std::vector<float>> channels;
};

FileImage
readDeep(const std::string& path)
{
    Imf::DeepScanLineInputFile file(path.c_str());
    const Imf::Header& header = file.header();
    const Imath::Box2i dw = header.dataWindow();
    FileImage img;
    img.minX = dw.min.x;
    img.minY = dw.min.y;
    img.width = dw.max.x - dw.min.x + 1;
    img.height = dw.max.y - dw.min.y + 1;
    const size_t pixels = size_t(img.width) * img.height;
    const ptrdiff_t origin = ptrdiff_t(dw.min.y) * img.width + dw.min.x;

    img.counts.resize(pixels);
    Imf::DeepFrameBuffer fb;
    fb.insertSampleCountSlice(Imf::Slice(Imf::UINT, reinterpret_cast<char*>(img.counts.data() - origin),
                                         sizeof(unsigned), sizeof(unsigned) * img.width));
    file.setFrameBuffer(fb);
    file.readPixelSampleCounts(dw.min.y, dw.max.y);

    img.offsets.resize(pixels);
    uint64_t total = 0;
    for (size_t i = 0; i < pixels; ++i) {
        img.offsets[i] = total;
        total += img.counts[i];
    }

    std::vector<std::vector<float*>> pointers;
    for (auto it = header.channels().begin(); it != header.channels().end(); ++it) {
        img.names.push_back(it.name());
        img.types.push_back(it.channel().type);
        img.channels.emplace_back(total);
        std::vector<float*> ptrs(pixels);
        for (size_t i = 0; i < pixels; ++i) {
            ptrs[i] = img.channels.back().data() + img.offsets[i];
        }
        pointers.push_back(std::move(ptrs));
    }
    for (size_t c = 0; c < img.names.size(); ++c) {
        fb.insert(img.names[c], Imf::DeepSlice(Imf::FLOAT, reinterpret_cast<char*>(pointers[c].data() - origin),
                                               sizeof(float*), sizeof(float*) * img.width, sizeof(float)));
    }
    file.setFrameBuffer(fb);
    file.readPixels(dw.min.y, dw.max.y);
    return img;
}

bool
sameValue(float band, float file, Imf::PixelType type)
{
    const float expected = type == Imf::HALF ? float(half(band)) : band;
    return std::memcmp(&expected, &file, sizeof(float)) == 0;
}

// Returns the number of mismatching pixels, describing the first in firstMismatch.
uint64_t
compare(const Frame& frame, const FileImage& img, bool topDown, std::string& firstMismatch)
{
    std::vector<int> fileChannel;
    for (const std::string& name : frame.names) {
        int found = -1;
        for (size_t c = 0; c < img.names.size(); ++c) {
            if (img.names[c] == name) {
                found = int(c);
            }
        }
        fileChannel.push_back(found);
    }

    uint64_t mismatches = 0;
    const size_t nChannels = frame.names.size();
    for (const auto& entry : frame.bands) {
        const Band& band = entry.second;
        size_t sample = 0;
        for (uint32_t row = band.mRowBegin; row < band.mRowEnd; ++row) {
            const int fileRow = topDown ? int(frame.height) - 1 - int(row) : int(row);
            for (uint32_t x = 0; x < frame.width; ++x) {
                const uint32_t count = band.mCounts[size_t(row - band.mRowBegin) * frame.width + x];
                const size_t pixel = size_t(fileRow) * img.width + x;
                bool same = img.counts[pixel] == count;
                for (uint32_t s = 0; same && s < count; ++s) {
                    for (size_t c = 0; same && c < nChannels; ++c) {
                        if (fileChannel[c] < 0) {
                            continue;
                        }
                        const float bandValue = band.mSamples[(sample + s) * nChannels + c];
                        const float fileValue = img.channels[fileChannel[c]][img.offsets[pixel] + s];
                        same = sameValue(bandValue, fileValue, img.types[fileChannel[c]]);
                    }
                }
                if (!same && mismatches++ == 0) {
                    std::ostringstream ostr;
                    ostr << "pixel (" << x << ", " << row << "): band " << count << " samples, file "
                         << img.counts[pixel];
                    firstMismatch = ostr.str();
                }
                sample += count;
            }
        }
    }
    return mismatches;
}

// Called with gMutex held once both the bands and the reference file of frameId are in.
void
compareFrame(uint32_t frameId)
{
    const Frame& frame = gFrames[frameId];
    const Reference& ref = gReferences[frameId];
    std::ostringstream ostr;
    ostr << "frame " << frameId << ": " << frame.width << "x" << frame.height << ", " << frame.bandCount
         << " bands over "
         << std::chrono::duration<double, std::milli>(frame.last - frame.first).count() << " ms, channels";
    for (const std::string& name : frame.names) {
        ostr << " " << name;
    }
    ostr << "; batch write " << ref.writeMs << " ms to " << ref.path;
    logLine(ostr.str());

    try {
        const FileImage img = readDeep(ref.path);
        if (uint32_t(img.width) != frame.width || uint32_t(img.height) != frame.height) {
            logLine("  FAIL: the file's data window is " + std::to_string(img.width) + "x" +
                    std::to_string(img.height));
        } else {
            std::string fileNames;
            for (const std::string& name : img.names) {
                fileNames += " " + name;
            }
            logLine("  file channels" + fileNames);
            for (const std::string& name : frame.names) {
                bool found = false;
                for (const std::string& fileName : img.names) {
                    found = found || fileName == name;
                }
                if (!found) {
                    logLine("  note: band channel " + name + " is not in the file and is not compared");
                }
            }
            std::string bottomUpFirst;
            std::string topDownFirst;
            const uint64_t bottomUp = compare(frame, img, false, bottomUpFirst);
            const uint64_t topDown = compare(frame, img, true, topDownFirst);
            if (bottomUp == 0 || topDown == 0) {
                logLine(std::string("  PASS: bands equal the batch deep file, rows ") +
                        (bottomUp == 0 ? "bottom-up" : "top-down"));
            } else {
                logLine("  FAIL: " + std::to_string(bottomUp) + " pixels differ bottom-up (first " + bottomUpFirst +
                        "), " + std::to_string(topDown) + " top-down (first " + topDownFirst + ")");
            }
        }
    } catch (const std::exception& e) {
        logLine(std::string("  FAIL: reading the deep file: ") + e.what());
    }

    if (const char* done = std::getenv("DEEP_SHIM_DONE")) {
        if (FILE* f = std::fopen(done, "w")) {
            std::fprintf(f, "%u\n", frameId);
            std::fclose(f);
        }
    }
    gFrames.erase(frameId);
    gReferences.erase(frameId);
}

bool
complete(uint32_t frameId)
{
    auto it = gFrames.find(frameId);
    return it != gFrames.end() && it->second.bands.size() == it->second.bandCount &&
           gReferences.count(frameId) != 0;
}

void
writeReference(moonray::rndr::RenderContext* ctx)
{
    using namespace moonray;
    const rndr::RenderOutputDriver* rod = ctx->getRenderOutputDriver();
    if (!rod) {
        return;
    }
    std::string path;
    for (unsigned i = 0; i < rod->getNumberOfRenderOutputs() && path.empty(); ++i) {
        const scene_rdl2::rdl2::RenderOutput* ro = rod->getRenderOutput(i);
        if (ro->getOutputType() == "deep") {
            path = ro->getFileName();
        }
    }
    if (path.empty()) {
        logLine("no deep RenderOutput to compare with");
        return;
    }

    const auto start = std::chrono::steady_clock::now();
    pbr::CryptomatteBuffer* crypto = ctx->getCryptomatteBuffer();
    scene_rdl2::fb_util::HeatMapBuffer heatMap;
    ctx->snapshotHeatMapBuffer(&heatMap, true, true);
    scene_rdl2::fb_util::FloatBuffer weight;
    ctx->snapshotWeightBuffer(&weight, true, true);
    std::vector<scene_rdl2::fb_util::VariablePixelBuffer> aovs;
    ctx->snapshotAovBuffers(aovs, true, true);
    scene_rdl2::fb_util::RenderBuffer odd;
    ctx->snapshotRenderBufferOdd(&odd, true, true);
    std::vector<scene_rdl2::fb_util::VariablePixelBuffer> displayFilters;
    ctx->snapshotDisplayFilterBuffers(displayFilters, true, true);
    rod->writeFinal(ctx->getDeepBuffer(), crypto, &heatMap, &weight, &odd, aovs, displayFilters, nullptr);
    if (!rod->loggingErrorAndInfo(nullptr)) {
        logLine("batch write FAILED");
        return;
    }
    Reference ref;
    ref.path = path;
    ref.writeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (gFrames.count(gLastFrameId) && !gReferences.count(gLastFrameId)) {
        gReferences[gLastFrameId] = ref;
        if (complete(gLastFrameId)) {
            compareFrame(gLastFrameId);
        }
    } else {
        gPending = ref;
        gHavePending = true;
    }
}

} // namespace

// Bands may be serialised on a thread other than the one that stops the frame, and after it.
void
mcrt::DeepFrame::serialize(arras4::api::DataOutStream& to) const
{
    using Serialize = void (*)(const mcrt::DeepFrame*, arras4::api::DataOutStream&);
    static Serialize real = reinterpret_cast<Serialize>(
        dlsym(RTLD_NEXT, "_ZNK4mcrt9DeepFrame9serializeERN6arras43api13DataOutStreamE"));
    real(this, to);

    std::lock_guard<std::mutex> lock(gMutex);
    Frame& frame = gFrames[mFrameId];
    const auto now = std::chrono::steady_clock::now();
    if (frame.bands.empty()) {
        frame.width = mWidth;
        frame.height = mHeight;
        frame.bandCount = mBandCount;
        frame.names = mChannelNames;
        frame.first = now;
        if (gHavePending) {
            gReferences[mFrameId] = gPending;
            gHavePending = false;
        }
    }
    frame.last = now;
    if (mBandCount == 0) {
        logLine("frame " + std::to_string(mFrameId) + ": sent without deep");
        gFrames.erase(mFrameId);
        return;
    }
    frame.bands[mBandIndex] = Band{mRowBegin, mRowEnd, mCounts, mSamples};
    gLastFrameId = mFrameId;
    if (complete(mFrameId)) {
        compareFrame(mFrameId);
    }
}

void
moonray::rndr::RenderContext::stopFrame(const bool simulationMode)
{
    using StopFrame = void (*)(moonray::rndr::RenderContext*, bool);
    static StopFrame real =
        reinterpret_cast<StopFrame>(dlsym(RTLD_NEXT, "_ZN7moonray4rndr13RenderContext9stopFrameEb"));
    {
        std::lock_guard<std::mutex> lock(gMutex);
        if (isFrameRendering() && isFrameComplete() && getDeepBuffer()) {
            writeReference(this);
        }
    }
    real(this, simulationMode);
}
