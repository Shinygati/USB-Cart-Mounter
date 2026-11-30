#pragma once
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define USBCART_MAX_IMAGE_PARTS 1000
typedef struct {
    char image_name[256];
    char extension[5];
    char prefix[256];
    unsigned index;
    unsigned width;
    int split;
} UsbCartImageName;

static inline int usbcartAsciiEqual(const char *a, const char *b) {
    while (*a && *b) if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++)) return 0;
    return *a == *b;
}
static inline int usbcartNumber(const char *s, unsigned *value) {
    if (!*s) return 0;
    unsigned n = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || n >= USBCART_MAX_IMAGE_PARTS) return 0;
        n = n * 10 + (unsigned)(*s - '0');
    }
    if (n >= USBCART_MAX_IMAGE_PARTS) return 0;
    *value = n; return 1;
}
static inline int usbcartImageName(const char *path, UsbCartImageName *out) {
    memset(out, 0, sizeof(*out));
    const char *name = strrchr(path, '/'); name = name ? name + 1 : path;
    size_t length = strlen(name);
    if (!length || length >= sizeof(out->image_name)) return 0;
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    char base[256]; memcpy(base, name, length + 1);
    unsigned part;
    if (usbcartNumber(dot + 1, &part)) {
        out->split = 1; out->index = part; out->width = (unsigned)strlen(dot + 1);
        size_t prefix = (size_t)(dot - name + 1);
        memcpy(out->prefix, name, prefix); out->prefix[prefix] = 0;
        base[dot - name] = 0;
    } else if (strlen(dot) >= 4 && tolower((unsigned char)dot[1]) == 'x' && tolower((unsigned char)dot[2]) == 'c' && usbcartNumber(dot + 3, &part)) {
        out->split = 1; out->index = part; out->width = (unsigned)strlen(dot + 3);
        memcpy(out->prefix, name, (size_t)(dot - name + 3));
        snprintf(base + (dot - name), sizeof(base) - (size_t)(dot - name), ".xci");
    } else if (strlen(dot) >= 4 && tolower((unsigned char)dot[1]) == 'n' && tolower((unsigned char)dot[2]) == 's' && usbcartNumber(dot + 3, &part)) {
        out->split = 1; out->index = part; out->width = (unsigned)strlen(dot + 3);
        memcpy(out->prefix, name, (size_t)(dot - name + 3));
        snprintf(base + (dot - name), sizeof(base) - (size_t)(dot - name), ".nsp");
    }
    const char *ext = strrchr(base, '.');
    if (!ext || !(usbcartAsciiEqual(ext, ".nsp") || usbcartAsciiEqual(ext, ".nsz") || usbcartAsciiEqual(ext, ".xci") || usbcartAsciiEqual(ext, ".xcz"))) return 0;
    memcpy(out->image_name, base, strlen(base) + 1);
    for (unsigned i = 0; i < 4; i++) out->extension[i] = (char)tolower((unsigned char)ext[i]);
    return 1;
}
static inline int usbcartPartName(const UsbCartImageName *name, unsigned index, char *out, size_t size) {
    if (index >= USBCART_MAX_IMAGE_PARTS) return 0;
    int written = snprintf(out, size, "%s%0*u", name->prefix, (int)name->width, index);
    return written > 0 && (size_t)written < size;
}
static inline int usbcartSdGamesPath(const char *path) {
    const char *root = "sdmc:/games";
    size_t length = strlen(root);
    if (strncmp(path, root, length) || (path[length] && path[length] != '/')) return 0;
    if (strchr(path, '\\') || strchr(path + 5, ':') || strstr(path, "//")) return 0;
    const char *part = path + 6;
    while (*part) {
        const char *end = strchr(part, '/');
        size_t n = end ? (size_t)(end - part) : strlen(part);
        if ((n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.')) return 0;
        if (!end) break;
        part = end + 1;
    }
    return 1;
}
