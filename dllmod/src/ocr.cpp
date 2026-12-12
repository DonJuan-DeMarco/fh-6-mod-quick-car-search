// See ocr.hpp. Mirrors quicksearch/ocr.py: English engine if installed, else
// the user's languages; big frames are downscaled to the engine's limit and
// the word boxes mapped back.
#include "ocr.hpp"

#include <algorithm>
#include <stdexcept>

#if defined(_MSC_VER)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#endif

namespace qs {

#if defined(_MSC_VER)

namespace wf = winrt::Windows::Foundation;
namespace wg = winrt::Windows::Globalization;
namespace wi = winrt::Windows::Graphics::Imaging;
namespace wo = winrt::Windows::Media::Ocr;
namespace ws = winrt::Windows::Storage::Streams;

namespace {

thread_local wo::OcrEngine t_engine{nullptr};

wo::OcrEngine make_engine() {
    for (const wchar_t* tag : {L"en-US", L"en-GB", L"en"}) {
        try {
            wg::Language lang(tag);
            if (wo::OcrEngine::IsLanguageSupported(lang)) {
                auto e = wo::OcrEngine::TryCreateFromLanguage(lang);
                if (e) return e;
            }
        } catch (...) {
        }
    }
    return wo::OcrEngine::TryCreateFromUserProfileLanguages();
}

}  // namespace

bool ocr_thread_begin(std::string& error) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (const winrt::hresult_error& e) {
        if (e.code() != RPC_E_CHANGED_MODE) {
            error = "Windows OCR couldn't start (" + winrt::to_string(e.message()) + ")";
            return false;
        }
    }
    try {
        t_engine = make_engine();
    } catch (const winrt::hresult_error& e) {
        error = "Windows OCR couldn't start (" + winrt::to_string(e.message()) + ")";
        return false;
    }
    if (!t_engine) {
        error = "Windows has no OCR language. Add English in Settings > Time & language > Language";
        return false;
    }
    log("OCR language: %s", winrt::to_string(t_engine.RecognizerLanguage().LanguageTag()).c_str());
    return true;
}

void ocr_thread_end() {
    t_engine = nullptr;
    winrt::uninit_apartment();
}

std::vector<jump::Word> ocr_words(const Frame& frame, const int* box, double zoom) {
    if (!t_engine) throw std::runtime_error("OCR not started");
    int x0 = 0, y0 = 0, x1 = frame.w, y1 = frame.h;
    if (box) {
        x0 = std::clamp(box[0], 0, frame.w);
        y0 = std::clamp(box[1], 0, frame.h);
        x1 = std::clamp(box[2], x0, frame.w);
        y1 = std::clamp(box[3], y0, frame.h);
    }
    int sw = x1 - x0, sh = y1 - y0;
    if (sw < 8 || sh < 8) return {};
    // Windows OCR caps the image size; downscale (box filter) and map back.
    double max_dim = 2600;
    try {
        max_dim = static_cast<double>(wo::OcrEngine::MaxImageDimension());
    } catch (...) {
    }
    double scale = std::min(std::max(1.0, zoom), max_dim / std::max(sw, sh));
    int dw = std::max(1, static_cast<int>(sw * scale)), dh = std::max(1, static_cast<int>(sh * scale));
    std::vector<std::uint8_t> px(static_cast<size_t>(dw) * dh * 4);
    for (int y = 0; y < dh; ++y) {
        int sy0 = y0 + static_cast<int>(static_cast<double>(y) * sh / dh);
        int sy1 = std::max(sy0 + 1, y0 + static_cast<int>(static_cast<double>(y + 1) * sh / dh));
        for (int x = 0; x < dw; ++x) {
            int sx0 = x0 + static_cast<int>(static_cast<double>(x) * sw / dw);
            int sx1 = std::max(sx0 + 1, x0 + static_cast<int>(static_cast<double>(x + 1) * sw / dw));
            unsigned acc[3] = {0, 0, 0}, n = 0;
            for (int yy = sy0; yy < sy1; ++yy) {
                const std::uint8_t* s = &frame.bgra[(static_cast<size_t>(yy) * frame.w + sx0) * 4];
                for (int xx = sx0; xx < sx1; ++xx, s += 4, ++n) {
                    acc[0] += s[0];
                    acc[1] += s[1];
                    acc[2] += s[2];
                }
            }
            std::uint8_t* d = &px[(static_cast<size_t>(y) * dw + x) * 4];
            d[0] = static_cast<std::uint8_t>(acc[0] / n);
            d[1] = static_cast<std::uint8_t>(acc[1] / n);
            d[2] = static_cast<std::uint8_t>(acc[2] / n);
            d[3] = 255;
        }
    }
    std::vector<jump::Word> words;
    try {
        ws::DataWriter writer;
        writer.WriteBytes(winrt::array_view<const std::uint8_t>(px.data(), px.data() + px.size()));
        auto bmp = wi::SoftwareBitmap::CreateCopyFromBuffer(writer.DetachBuffer(), wi::BitmapPixelFormat::Bgra8, dw,
                                                            dh, wi::BitmapAlphaMode::Premultiplied);
        auto result = t_engine.RecognizeAsync(bmp).get();
        for (const auto& line : result.Lines()) {
            for (const auto& w : line.Words()) {
                wf::Rect r = w.BoundingRect();
                words.push_back({winrt::to_string(w.Text()), x0 + static_cast<int>(r.X / scale),
                                 y0 + static_cast<int>(r.Y / scale), static_cast<int>(r.Width / scale),
                                 static_cast<int>(r.Height / scale)});
            }
        }
    } catch (const winrt::hresult_error& e) {
        throw std::runtime_error("OCR failed: " + winrt::to_string(e.message()));
    }
    return words;
}

#else

bool ocr_thread_begin(std::string& error) {
    error = "this build has no OCR (built without MSVC)";
    return false;
}
void ocr_thread_end() {}
std::vector<jump::Word> ocr_words(const Frame&, const int*, double) { throw std::runtime_error("no OCR in this build"); }

#endif

}  // namespace qs
