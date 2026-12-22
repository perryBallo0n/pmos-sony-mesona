#ifndef MIRO_XIMAGE_H
#define MIRO_XIMAGE_H

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

struct miro_ximage {
    cairo_surface_t *surface;
    XImage *image;
    uint32_t pixels[3][256];
    bool shared, native32;
};

static inline bool miro_ximage_init(struct miro_ximage *buffer, Display *display,
                                    Visual *visual, int depth, unsigned width, unsigned height)
{
    buffer->surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)width, (int)height);
    if (cairo_surface_status(buffer->surface) != CAIRO_STATUS_SUCCESS)
        return false;
    XImage *image = XCreateImage(display, visual, (unsigned)depth, ZPixmap, 0, NULL,
                                 width, height, 32, 0);
    buffer->image = image;
    if (!image)
        return false;
    const uint16_t one = 1;
    int order = *(const unsigned char *)&one ? LSBFirst : MSBFirst;
    buffer->native32 = image->bits_per_pixel == 32 && image->byte_order == order;
    const unsigned long masks[] = { visual->red_mask, visual->green_mask, visual->blue_mask };
    buffer->shared = buffer->native32 && image->bytes_per_line == cairo_image_surface_get_stride(buffer->surface) &&
                     masks[0] == 0xff0000 && masks[1] == 0xff00 && masks[2] == 0xff;
    if (buffer->shared) {
        image->data = (char *)cairo_image_surface_get_data(buffer->surface);
    } else {
        /* The Miro fbdev visual can expose BGR masks even with depth 24. */
        image->data = calloc(height, (size_t)image->bytes_per_line);
        for (size_t i = 0; i < 3; ++i) {
            unsigned long low = masks[i] & -masks[i];
            if (low)
                for (unsigned n = 0; n < 256; ++n)
                    buffer->pixels[i][n] = (uint32_t)(((n * (uint64_t)(masks[i] / low) + 127) / 255) * low);
        }
    }
    return image->data != NULL;
}

static inline void miro_ximage_present(struct miro_ximage *buffer, Display *display, Window win, GC gc)
{
    cairo_surface_flush(buffer->surface);
    XImage *image = buffer->image;
    if (!buffer->shared) {
        const unsigned char *data = cairo_image_surface_get_data(buffer->surface);
        int stride = cairo_image_surface_get_stride(buffer->surface);
        for (int y = 0; y < image->height; ++y) {
            const uint32_t *src = (const uint32_t *)(data + y * stride);
            uint32_t *dst = (uint32_t *)(image->data + y * image->bytes_per_line);
            for (int x = 0; x < image->width; ++x) {
                uint32_t rgb = src[x];
                uint32_t pixel = buffer->pixels[0][(rgb >> 16) & 255] |
                                 buffer->pixels[1][(rgb >> 8) & 255] |
                                 buffer->pixels[2][rgb & 255];
                if (buffer->native32)
                    dst[x] = pixel;
                else
                    XPutPixel(image, x, y, pixel);
            }
        }
    }
    XPutImage(display, win, gc, image, 0, 0, 0, 0, (unsigned)image->width, (unsigned)image->height);
    XFlush(display);
}

static inline void miro_ximage_destroy(struct miro_ximage *buffer)
{
    if (buffer->image) {
        if (buffer->shared)
            buffer->image->data = NULL;
        XDestroyImage(buffer->image);
    }
    if (buffer->surface)
        cairo_surface_destroy(buffer->surface);
}

#endif
