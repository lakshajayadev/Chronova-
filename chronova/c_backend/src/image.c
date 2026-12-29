#ifdef _WIN32
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include "image.h"

#include <math.h>
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#else
#include "image.h"

#include <jpeglib.h>
#include <math.h>
#include <png.h>
#include <setjmp.h>
#endif

#ifdef _WIN32
static IWICImagingFactory *g_wic_factory = NULL;

bool img_system_init(void) {
    if (g_wic_factory) return true;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return false;
    }
    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IWICImagingFactory, (LPVOID *)&g_wic_factory);
    return SUCCEEDED(hr) && g_wic_factory != NULL;
}

void img_system_shutdown(void) {
    if (g_wic_factory) {
        IWICImagingFactory_Release(g_wic_factory);
        g_wic_factory = NULL;
    }
    CoUninitialize();
}
#else
bool img_system_init(void) { return true; }
void img_system_shutdown(void) {}
#endif

void img_free(ImageRGBA *img) {
    if (!img) return;
    free(img->pixels);
    img->pixels = NULL;
    img->width = 0;
    img->height = 0;
}

bool img_alloc(ImageRGBA *img, int width, int height) {
    if (!img || width <= 0 || height <= 0) return false;
    size_t total = (size_t)width * (size_t)height * 4u;
    uint8_t *px = (uint8_t *)calloc(1, total);
    if (!px) return false;
    img->width = width;
    img->height = height;
    img->pixels = px;
    return true;
}

bool img_clone(const ImageRGBA *src, ImageRGBA *dst) {
    if (!src || !src->pixels || !dst) return false;
    if (!img_alloc(dst, src->width, src->height)) return false;
    memcpy(dst->pixels, src->pixels, (size_t)src->width * (size_t)src->height * 4u);
    return true;
}

#ifdef _WIN32
static WICBitmapTransformOptions orientation_to_transform(uint16_t orient) {
    switch (orient) {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return (WICBitmapTransformOptions)(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return (WICBitmapTransformOptions)(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 8: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
    }
}

static uint16_t read_exif_orientation(IWICBitmapFrameDecode *frame) {
    IWICMetadataQueryReader *reader = NULL;
    if (FAILED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &reader)) || !reader) {
        return 1;
    }
    uint16_t orient = 1;
    PROPVARIANT val;
    PropVariantInit(&val);
    if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(reader, L"/app1/ifd/{ushort=274}", &val))) {
        if (val.vt == VT_UI2) orient = val.uiVal;
        else if (val.vt == VT_UI4) orient = (uint16_t)val.ulVal;
    }
    PropVariantClear(&val);
    IWICMetadataQueryReader_Release(reader);
    return orient;
}

bool img_decode(const uint8_t *payload, size_t len, bool for_upload, ImageRGBA *out, Problem *prob) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!payload || len == 0 || !img_system_init()) {
        problem_set(prob, 400, "This image could not be decoded.");
        return false;
    }
    if (len > 0xFFFFFFFFu) {
        problem_set(prob, 400, "Image dimensions exceed the prototype limit.");
        return false;
    }

    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapSource *source = NULL;
    IWICBitmapFlipRotator *rotator = NULL;
    IWICFormatConverter *converter = NULL;
    IWICBitmapScaler *scaler = NULL;
    bool ok = false;

    HRESULT hr = IWICImagingFactory_CreateStream(g_wic_factory, &stream);
    if (FAILED(hr)) goto cleanup;

    hr = IWICStream_InitializeFromMemory(stream, (BYTE *)payload, (DWORD)len);
    if (FAILED(hr)) goto cleanup;

    hr = IWICImagingFactory_CreateDecoderFromStream(
        g_wic_factory, (IStream *)stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) {
        problem_set(prob, 400, "This image could not be decoded.");
        goto cleanup;
    }

    GUID container = {0};
    hr = IWICBitmapDecoder_GetContainerFormat(decoder, &container);
    if (FAILED(hr) ||
        (!IsEqualGUID(&container, &GUID_ContainerFormatPng) &&
         !IsEqualGUID(&container, &GUID_ContainerFormatJpeg) &&
         !IsEqualGUID(&container, &GUID_ContainerFormatWebp))) {
        problem_set(prob, 400, "Use a JPG, PNG or WebP photo.");
        goto cleanup;
    }

    hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (FAILED(hr)) {
        problem_set(prob, 400, "This image could not be decoded.");
        goto cleanup;
    }

    UINT w = 0, h = 0;
    hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
    if (FAILED(hr) || w == 0 || h == 0) {
        problem_set(prob, 400, "This image could not be decoded.");
        goto cleanup;
    }

    uint64_t limit = for_upload ? 24000000ULL : 2000000ULL;
    UINT side = for_upload ? 10000U : 4096U;
    UINT max_wh = w > h ? w : h;
    if ((uint64_t)w * (uint64_t)h > limit || max_wh > side) {
        problem_set(prob, 400,
            for_upload ? "Upload limit: 24 million pixels, 10,000 per side."
                       : "Edited image limit: 2 million pixels and 4,096 pixels per side.");
        goto cleanup;
    }

    source = (IWICBitmapSource *)frame;
    IWICBitmapSource_AddRef(source);

    if (for_upload) {
        uint16_t orient = read_exif_orientation(frame);
        WICBitmapTransformOptions xform = orientation_to_transform(orient);
        if (xform != WICBitmapTransformRotate0) {
            if (SUCCEEDED(IWICImagingFactory_CreateBitmapFlipRotator(g_wic_factory, &rotator)) &&
                SUCCEEDED(IWICBitmapFlipRotator_Initialize(rotator, source, xform))) {
                IWICBitmapSource_Release(source);
                source = (IWICBitmapSource *)rotator;
                rotator = NULL;
                IWICBitmapSource_GetSize(source, &w, &h);
            } else if (rotator) {
                IWICBitmapFlipRotator_Release(rotator);
                rotator = NULL;
            }
        }
    }

    hr = IWICImagingFactory_CreateFormatConverter(g_wic_factory, &converter);
    if (FAILED(hr)) goto cleanup;
    hr = IWICFormatConverter_Initialize(
        converter, source, &GUID_WICPixelFormat32bppBGRA,
        WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) goto cleanup;

    IWICBitmapSource_Release(source);
    source = (IWICBitmapSource *)converter;
    converter = NULL;

    max_wh = w > h ? w : h;
    if (for_upload && ((uint64_t)w * (uint64_t)h > 2000000ULL || max_wh > 4096U)) {
        double s1 = 4096.0 / (double)max_wh;
        double s2 = sqrt(2000000.0 / ((double)w * (double)h));
        double scale = s1 < s2 ? s1 : s2;
        UINT nw = (UINT)((double)w * scale);
        UINT nh = (UINT)((double)h * scale);
        if (nw < 1) nw = 1;
        if (nh < 1) nh = 1;

        hr = IWICImagingFactory_CreateBitmapScaler(g_wic_factory, &scaler);
        if (FAILED(hr)) goto cleanup;
        hr = IWICBitmapScaler_Initialize(scaler, source, nw, nh, WICBitmapInterpolationModeCubic);
        if (FAILED(hr)) {
            IWICBitmapScaler_Release(scaler);
            scaler = NULL;
            hr = IWICImagingFactory_CreateBitmapScaler(g_wic_factory, &scaler);
            if (FAILED(hr)) goto cleanup;
            hr = IWICBitmapScaler_Initialize(scaler, source, nw, nh, WICBitmapInterpolationModeFant);
            if (FAILED(hr)) goto cleanup;
        }
        IWICBitmapSource_Release(source);
        source = (IWICBitmapSource *)scaler;
        scaler = NULL;
        w = nw;
        h = nh;
    }

    if (!img_alloc(out, (int)w, (int)h)) {
        problem_set(prob, 500, "Out of memory decoding image.");
        goto cleanup;
    }

    UINT stride = w * 4u;
    UINT buf_size = stride * h;
    hr = IWICBitmapSource_CopyPixels(source, NULL, stride, buf_size, out->pixels);
    if (FAILED(hr)) {
        img_free(out);
        problem_set(prob, 400, "This image could not be decoded.");
        goto cleanup;
    }

    /* Swizzle BGRA -> RGBA */
    size_t npx = (size_t)w * (size_t)h;
    for (size_t i = 0; i < npx; i++) {
        uint8_t *px = out->pixels + i * 4;
        uint8_t tmp = px[0];
        px[0] = px[2];
        px[2] = tmp;
    }
    ok = true;

cleanup:
    if (!ok && prob && prob->status == 0) {
        problem_set(prob, 400, "This image could not be decoded.");
    }
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (converter) IWICFormatConverter_Release(converter);
    if (rotator) IWICBitmapFlipRotator_Release(rotator);
    if (source) IWICBitmapSource_Release(source);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    return ok;
}

bool img_encode_png(const ImageRGBA *img, uint8_t **out_bytes, size_t *out_len, Problem *prob) {
    if (!img || !img->pixels || img->width <= 0 || img->height <= 0 || !out_bytes || !out_len) {
        problem_set(prob, 400, "Invalid image for PNG encoding.");
        return false;
    }
    if (!img_system_init()) {
        problem_set(prob, 500, "WIC initialization failed.");
        return false;
    }

    *out_bytes = NULL;
    *out_len = 0;

    IStream *mem_stream = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    uint8_t *bgra = NULL;
    bool ok = false;

    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &mem_stream);
    if (FAILED(hr)) goto cleanup;

    hr = IWICImagingFactory_CreateEncoder(g_wic_factory, &GUID_ContainerFormatPng, NULL, &encoder);
    if (FAILED(hr)) goto cleanup;

    hr = IWICBitmapEncoder_Initialize(encoder, mem_stream, WICBitmapEncoderNoCache);
    if (FAILED(hr)) goto cleanup;

    hr = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL);
    if (FAILED(hr)) goto cleanup;

    hr = IWICBitmapFrameEncode_Initialize(frame, NULL);
    if (FAILED(hr)) goto cleanup;

    hr = IWICBitmapFrameEncode_SetSize(frame, (UINT)img->width, (UINT)img->height);
    if (FAILED(hr)) goto cleanup;

    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &fmt);
    if (FAILED(hr)) goto cleanup;

    size_t npx = (size_t)img->width * (size_t)img->height;
    bgra = (uint8_t *)malloc(npx * 4u);
    if (!bgra) goto cleanup;
    for (size_t i = 0; i < npx; i++) {
        bgra[i * 4 + 0] = img->pixels[i * 4 + 2];
        bgra[i * 4 + 1] = img->pixels[i * 4 + 1];
        bgra[i * 4 + 2] = img->pixels[i * 4 + 0];
        bgra[i * 4 + 3] = img->pixels[i * 4 + 3];
    }

    UINT stride = (UINT)img->width * 4u;
    hr = IWICBitmapFrameEncode_WritePixels(frame, (UINT)img->height, stride, (UINT)(npx * 4u), bgra);
    if (FAILED(hr)) goto cleanup;

    hr = IWICBitmapFrameEncode_Commit(frame);
    if (FAILED(hr)) goto cleanup;
    hr = IWICBitmapEncoder_Commit(encoder);
    if (FAILED(hr)) goto cleanup;

    HGLOBAL hglobal = NULL;
    hr = GetHGlobalFromStream(mem_stream, &hglobal);
    if (FAILED(hr) || !hglobal) goto cleanup;

    STATSTG stat;
    memset(&stat, 0, sizeof(stat));
    if (FAILED(IStream_Stat(mem_stream, &stat, STATFLAG_NONAME))) goto cleanup;
    size_t total = (size_t)stat.cbSize.QuadPart;
    void *locked = GlobalLock(hglobal);
    if (!locked) goto cleanup;

    uint8_t *copy = (uint8_t *)malloc(total);
    if (copy) {
        memcpy(copy, locked, total);
        *out_bytes = copy;
        *out_len = total;
        ok = true;
    }
    GlobalUnlock(hglobal);

cleanup:
    if (!ok && prob && prob->status == 0) {
        problem_set(prob, 500, "PNG encoding failed.");
    }
    free(bgra);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (mem_stream) IStream_Release(mem_stream);
    return ok;
}
#else /* POSIX libpng + libjpeg implementation */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t offset;
} MemReader;

static void png_read_mem(png_structp png_ptr, png_bytep out, png_size_t count) {
    MemReader *r = (MemReader *)png_get_io_ptr(png_ptr);
    if (!r || r->offset + count > r->len) {
        png_error(png_ptr, "Unexpected EOF reading PNG");
        return;
    }
    memcpy(out, r->data + r->offset, count);
    r->offset += count;
}

static void png_write_mem(png_structp png_ptr, png_bytep data, png_size_t length) {
    Buf *b = (Buf *)png_get_io_ptr(png_ptr);
    if (!buf_append(b, data, length)) {
        png_error(png_ptr, "Out of memory writing PNG");
    }
}

static void png_flush_mem(png_structp png_ptr) { (void)png_ptr; }

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf env;
} JpgErr;

static void jpg_err_exit(j_common_ptr cinfo) {
    JpgErr *err = (JpgErr *)cinfo->err;
    longjmp(err->env, 1);
}

static bool downscale_upload_if_needed(ImageRGBA *img, Problem *prob) {
    uint64_t w = (uint64_t)img->width;
    uint64_t h = (uint64_t)img->height;
    uint64_t max_wh = w > h ? w : h;
    if (w * h <= 2000000ULL && max_wh <= 4096ULL) return true;

    double s1 = 4096.0 / (double)max_wh;
    double s2 = sqrt(2000000.0 / ((double)w * (double)h));
    double scale = s1 < s2 ? s1 : s2;
    int nw = (int)((double)w * scale);
    int nh = (int)((double)h * scale);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;

    ImageRGBA scaled = {0};
    if (!img_alloc(&scaled, nw, nh)) {
        problem_set(prob, 500, "Out of memory scaling uploaded image.");
        return false;
    }
    for (int y = 0; y < nh; y++) {
        int sy = (int)(((double)y / (double)nh) * (double)h);
        if (sy >= (int)h) sy = (int)h - 1;
        for (int x = 0; x < nw; x++) {
            int sx = (int)(((double)x / (double)nw) * (double)w);
            if (sx >= (int)w) sx = (int)w - 1;
            const uint8_t *sp = img->pixels + ((size_t)sy * (size_t)w + (size_t)sx) * 4u;
            uint8_t *dp = scaled.pixels + ((size_t)y * (size_t)nw + (size_t)x) * 4u;
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = sp[3];
        }
    }
    img_free(img);
    *img = scaled;
    return true;
}

static bool decode_png_mem(const uint8_t *payload, size_t len, bool for_upload, ImageRGBA *out, Problem *prob) {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, NULL, NULL);
        return false;
    }
    png_bytep *rows = NULL;
    if (setjmp(png_jmpbuf(png))) {
        free(rows);
        img_free(out);
        png_destroy_read_struct(&png, &info, NULL);
        if (prob && prob->status == 0) problem_set(prob, 400, "This PNG image could not be decoded.");
        return false;
    }

    MemReader reader = { payload, len, 0 };
    png_set_read_fn(png, &reader, png_read_mem);
    png_read_info(png, info);

    png_uint_32 w = 0, h = 0;
    int bit_depth = 0, color_type = 0;
    png_get_IHDR(png, info, &w, &h, &bit_depth, &color_type, NULL, NULL, NULL);
    if (w == 0 || h == 0) png_error(png, "Empty PNG");

    uint64_t limit = for_upload ? 24000000ULL : 2000000ULL;
    uint32_t side = for_upload ? 10000U : 4096U;
    uint32_t max_wh = w > h ? w : h;
    if ((uint64_t)w * (uint64_t)h > limit || max_wh > side) {
        problem_set(prob, 400,
            for_upload ? "Upload limit: 24 million pixels, 10,000 per side."
                       : "Edited image limit: 2 million pixels and 4,096 pixels per side.");
        png_error(png, "Dimensions exceed limit");
    }

    if (bit_depth == 16) png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY ||
        color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png);
    }
    png_read_update_info(png, info);

    if (!img_alloc(out, (int)w, (int)h)) {
        problem_set(prob, 500, "Out of memory decoding PNG.");
        png_error(png, "OOM");
    }
    rows = (png_bytep *)malloc((size_t)h * sizeof(png_bytep));
    if (!rows) png_error(png, "OOM");
    for (png_uint_32 y = 0; y < h; y++) {
        rows[y] = out->pixels + (size_t)y * (size_t)w * 4u;
    }
    png_read_image(png, rows);
    free(rows);
    png_destroy_read_struct(&png, &info, NULL);
    return for_upload ? downscale_upload_if_needed(out, prob) : true;
}

static bool decode_jpeg_mem(const uint8_t *payload, size_t len, bool for_upload, ImageRGBA *out, Problem *prob) {
    struct jpeg_decompress_struct cinfo;
    JpgErr jerr;
    memset(&cinfo, 0, sizeof(cinfo));
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpg_err_exit;
    uint8_t *row_buf = NULL;

    if (setjmp(jerr.env)) {
        free(row_buf);
        img_free(out);
        jpeg_destroy_decompress(&cinfo);
        if (prob && prob->status == 0) problem_set(prob, 400, "This JPEG image could not be decoded.");
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, payload, (unsigned long)len);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);

    uint32_t w = cinfo.output_width;
    uint32_t h = cinfo.output_height;
    uint64_t limit = for_upload ? 24000000ULL : 2000000ULL;
    uint32_t side = for_upload ? 10000U : 4096U;
    uint32_t max_wh = w > h ? w : h;
    if (w == 0 || h == 0 || (uint64_t)w * (uint64_t)h > limit || max_wh > side) {
        problem_set(prob, 400,
            for_upload ? "Upload limit: 24 million pixels, 10,000 per side."
                       : "Edited image limit: 2 million pixels and 4,096 pixels per side.");
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    if (!img_alloc(out, (int)w, (int)h)) {
        problem_set(prob, 500, "Out of memory decoding JPEG.");
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    row_buf = (uint8_t *)malloc((size_t)w * 3u);
    if (!row_buf) {
        img_free(out);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    while (cinfo.output_scanline < h) {
        uint32_t y = cinfo.output_scanline;
        JSAMPROW rp[1] = { row_buf };
        jpeg_read_scanlines(&cinfo, rp, 1);
        uint8_t *dst = out->pixels + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; x++) {
            dst[x * 4 + 0] = row_buf[x * 3 + 0];
            dst[x * 4 + 1] = row_buf[x * 3 + 1];
            dst[x * 4 + 2] = row_buf[x * 3 + 2];
            dst[x * 4 + 3] = 255;
        }
    }
    free(row_buf);
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return for_upload ? downscale_upload_if_needed(out, prob) : true;
}

bool img_decode(const uint8_t *payload, size_t len, bool for_upload, ImageRGBA *out, Problem *prob) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!payload || len < 4) {
        problem_set(prob, 400, "This image could not be decoded.");
        return false;
    }
    if (len >= 8 && png_sig_cmp(payload, 0, 8) == 0) {
        return decode_png_mem(payload, len, for_upload, out, prob);
    }
    if (payload[0] == 0xFF && payload[1] == 0xD8 && payload[2] == 0xFF) {
        return decode_jpeg_mem(payload, len, for_upload, out, prob);
    }
    problem_set(prob, 400, "Use a JPG or PNG photo.");
    return false;
}

bool img_encode_png(const ImageRGBA *img, uint8_t **out_bytes, size_t *out_len, Problem *prob) {
    if (!img || !img->pixels || img->width <= 0 || img->height <= 0 || !out_bytes || !out_len) {
        problem_set(prob, 400, "Invalid image for PNG encoding.");
        return false;
    }
    *out_bytes = NULL;
    *out_len = 0;

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) {
        problem_set(prob, 500, "PNG writer initialization failed.");
        return false;
    }
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_write_struct(&png, NULL);
        problem_set(prob, 500, "PNG info initialization failed.");
        return false;
    }

    Buf out_buf;
    buf_init(&out_buf);
    png_bytep *rows = NULL;
    if (setjmp(png_jmpbuf(png))) {
        free(rows);
        buf_free(&out_buf);
        png_destroy_write_struct(&png, &info);
        problem_set(prob, 500, "PNG encoding failed.");
        return false;
    }

    png_set_write_fn(png, &out_buf, png_write_mem, png_flush_mem);
    png_set_IHDR(png, info, (png_uint_32)img->width, (png_uint_32)img->height,
                 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    rows = (png_bytep *)malloc((size_t)img->height * sizeof(png_bytep));
    if (!rows) png_error(png, "OOM");
    for (int y = 0; y < img->height; y++) {
        rows[y] = img->pixels + (size_t)y * (size_t)img->width * 4u;
    }
    png_write_image(png, rows);
    png_write_end(png, NULL);
    free(rows);
    png_destroy_write_struct(&png, &info);

    *out_bytes = (uint8_t *)out_buf.data;
    *out_len = out_buf.len;
    return true;
}
#endif

static inline void put_px(ImageRGBA *img, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || y < 0 || x >= img->width || y >= img->height) return;
    uint8_t *p = img->pixels + ((size_t)y * (size_t)img->width + (size_t)x) * 4u;
    if (a == 255) {
        p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
    } else if (a > 0) {
        uint32_t inv = 255u - a;
        p[0] = (uint8_t)((p[0] * inv + r * a) / 255u);
        p[1] = (uint8_t)((p[1] * inv + g * a) / 255u);
        p[2] = (uint8_t)((p[2] * inv + b * a) / 255u);
        p[3] = 255;
    }
}

void img_draw_circle_outline(ImageRGBA *img, int cx, int cy, int radius, int thickness,
                             uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!img || !img->pixels) return;
    int r_out = radius;
    int r_in = radius - thickness;
    if (r_in < 0) r_in = 0;
    int r_out2 = r_out * r_out;
    int r_in2 = r_in * r_in;
    for (int y = cy - r_out; y <= cy + r_out; y++) {
        for (int x = cx - r_out; x <= cx + r_out; x++) {
            int dx = x - cx, dy = y - cy;
            int d2 = dx * dx + dy * dy;
            if (d2 <= r_out2 && d2 >= r_in2) {
                put_px(img, x, y, r, g, b, a);
            }
        }
    }
}

void img_draw_rounded_rect(ImageRGBA *img, int x0, int y0, int x1, int y1, int radius,
                           uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!img || !img->pixels) return;
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    int w = x1 - x0, h = y1 - y0;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    int r2 = radius * radius;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            bool inside = true;
            if (x < x0 + radius && y < y0 + radius) {
                int dx = (x0 + radius) - x, dy = (y0 + radius) - y;
                inside = (dx * dx + dy * dy <= r2);
            } else if (x > x1 - radius && y < y0 + radius) {
                int dx = x - (x1 - radius), dy = (y0 + radius) - y;
                inside = (dx * dx + dy * dy <= r2);
            } else if (x < x0 + radius && y > y1 - radius) {
                int dx = (x0 + radius) - x, dy = y - (y1 - radius);
                inside = (dx * dx + dy * dy <= r2);
            } else if (x > x1 - radius && y > y1 - radius) {
                int dx = x - (x1 - radius), dy = y - (y1 - radius);
                inside = (dx * dx + dy * dy <= r2);
            }
            if (inside) put_px(img, x, y, r, g, b, a);
        }
    }
}

/* Compact 5x7 uppercase bitmap glyphs used for "FOREST WALK" demo badge */
static void glyph_5x7(char c, uint8_t rows[7]) {
    memset(rows, 0, 7);
    switch (c) {
        case 'F': rows[0]=31; rows[1]=16; rows[2]=16; rows[3]=30; rows[4]=16; rows[5]=16; rows[6]=16; break;
        case 'O': rows[0]=14; rows[1]=17; rows[2]=17; rows[3]=17; rows[4]=17; rows[5]=17; rows[6]=14; break;
        case 'R': rows[0]=30; rows[1]=17; rows[2]=17; rows[3]=30; rows[4]=20; rows[5]=18; rows[6]=17; break;
        case 'E': rows[0]=31; rows[1]=16; rows[2]=16; rows[3]=30; rows[4]=16; rows[5]=16; rows[6]=31; break;
        case 'S': rows[0]=15; rows[1]=16; rows[2]=16; rows[3]=14; rows[4]=1;  rows[5]=1;  rows[6]=30; break;
        case 'T': rows[0]=31; rows[1]=4;  rows[2]=4;  rows[3]=4;  rows[4]=4;  rows[5]=4;  rows[6]=4;  break;
        case 'W': rows[0]=17; rows[1]=17; rows[2]=17; rows[3]=21; rows[4]=21; rows[5]=27; rows[6]=17; break;
        case 'A': rows[0]=14; rows[1]=17; rows[2]=17; rows[3]=31; rows[4]=17; rows[5]=17; rows[6]=17; break;
        case 'L': rows[0]=16; rows[1]=16; rows[2]=16; rows[3]=16; rows[4]=16; rows[5]=16; rows[6]=31; break;
        case 'K': rows[0]=17; rows[1]=18; rows[2]=20; rows[3]=24; rows[4]=20; rows[5]=18; rows[6]=17; break;
        default: break;
    }
}

void img_draw_text(ImageRGBA *img, int x, int y, const char *text, int pixel_height,
                   uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!img || !img->pixels || !text) return;
    int scale = pixel_height / 7;
    if (scale < 1) scale = 1;
    int cursor_x = x;
    for (const char *p = text; *p; p++) {
        uint8_t rows[7];
        glyph_5x7(*p, rows);
        for (int ry = 0; ry < 7; ry++) {
            for (int rx = 0; rx < 5; rx++) {
                if (rows[ry] & (1 << (4 - rx))) {
                    for (int sy = 0; sy < scale; sy++) {
                        for (int sx = 0; sx < scale; sx++) {
                            put_px(img, cursor_x + rx * scale + sx, y + ry * scale + sy, r, g, b, a);
                        }
                    }
                }
            }
        }
        cursor_x += 6 * scale;
    }
}

void img_to_grayscale(ImageRGBA *img) {
    if (!img || !img->pixels) return;
    size_t npx = (size_t)img->width * (size_t)img->height;
    for (size_t i = 0; i < npx; i++) {
        uint8_t *p = img->pixels + i * 4;
        uint8_t lum = (uint8_t)((299u * p[0] + 587u * p[1] + 114u * p[2] + 500u) / 1000u);
        p[0] = lum;
        p[1] = lum;
        p[2] = lum;
    }
}
