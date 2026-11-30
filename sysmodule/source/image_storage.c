#include "image_storage.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_BINARY
#define O_BINARY 0
#endif

void usbcartImageFileForget(UsbCartImageFile *image) {
    memset(image, 0, sizeof(*image));
    image->first_fd = image->active_fd = -1;
}
void usbcartImageFileClose(UsbCartImageFile *image) {
    if (image->active_fd >= 0 && image->active_fd != image->first_fd) close(image->active_fd);
    if (image->first_fd >= 0) close(image->first_fd);
    usbcartImageFileForget(image);
}
static int partPath(const UsbCartImageFile *image, unsigned part, char *path, size_t size) {
    if (!image->naming.split) {
        int n = snprintf(path, size, "%s", image->path);
        return n >= 0 && (size_t)n < size ? 0 : -1;
    }
    char name[256];
    if (!usbcartPartName(&image->naming, part, name, sizeof(name))) return -1;
    size_t length = strlen(image->directory);
    int n = snprintf(path, size, "%s%s%s", image->directory, length && image->directory[length - 1] == '/' ? "" : "/", name);
    if (n < 0 || (size_t)n >= size) { errno = ENAMETOOLONG; return -1; }
    return 0;
}
static int inspectParts(UsbCartImageFile *image) {
    bool seen[USBCART_MAX_IMAGE_PARTS] = {false};
    unsigned highest = 0;
    DIR *dir = opendir(image->directory);
    if (!dir) return -1;
    struct dirent *entry;
    int result = 0;
    while ((entry = readdir(dir)) != NULL) {
        unsigned index;
        if (!image->naming.prefix[0]) {
            if (!usbcartNumber(entry->d_name, &index)) continue;
        } else {
            UsbCartImageName candidate;
            if (!usbcartImageName(entry->d_name, &candidate) || !candidate.split || !usbcartAsciiEqual(candidate.image_name, image->naming.image_name)) continue;
            if (!usbcartAsciiEqual(candidate.prefix, image->naming.prefix)) continue;
            index = candidate.index;
        }
        char expected[256];
        if (!usbcartPartName(&image->naming, index, expected, sizeof(expected)) || !usbcartAsciiEqual(expected, entry->d_name) || seen[index]) { errno = EINVAL; result = -1; break; }
        seen[index] = true;
        if (index > highest) highest = index;
    }
    closedir(dir);
    if (result) return result;
    image->count = highest + 1;
    uint64_t total = 0;
    for (unsigned i = 0; i < image->count; i++) {
        if (!seen[i]) { errno = ENOENT; return -1; }
        char path[768]; struct stat info;
        if (partPath(image, i, path, sizeof(path)) || stat(path, &info)) return -1;
        if (!S_ISREG(info.st_mode) || info.st_size <= 0 || (uint64_t)info.st_size > (uint64_t)INT64_MAX - total) { errno = EINVAL; return -1; }
        total += (uint64_t)info.st_size; image->ends[i] = total;
    }
    image->size = total;
    return 0;
}
int usbcartImageFileOpen(UsbCartImageFile *image, const char *path) {
    usbcartImageFileForget(image);
    if (!path || strlen(path) >= sizeof(image->path)) { errno = ENAMETOOLONG; return -1; }
    strcpy(image->path, path);
    struct stat info;
    if (stat(path, &info)) return -1;
    UsbCartImageName parsed;
    if (!usbcartImageName(path, &parsed) || (parsed.split && parsed.index != 0)) { errno = EINVAL; return -1; }
    image->naming = parsed;
    if (S_ISDIR(info.st_mode)) {
        if (parsed.split) { errno = EINVAL; return -1; }
        strcpy(image->directory, path);
        image->naming.split = 1; image->naming.prefix[0] = 0;
        char first[768]; struct stat first_info;
        int n = snprintf(first, sizeof(first), "%s/00", path);
        if (n < 0 || (size_t)n >= sizeof(first)) { errno = ENAMETOOLONG; return -1; }
        image->naming.width = stat(first, &first_info) == 0 ? 2 : 1;
        if (inspectParts(image)) return -1;
    } else if (parsed.split) {
        const char *slash = strrchr(path, '/');
        size_t length = slash ? (size_t)(slash - path + 1) : 1;
        if (slash) { memcpy(image->directory, path, length); image->directory[length] = 0; }
        else strcpy(image->directory, ".");
        if (inspectParts(image)) return -1;
    } else {
        if (!S_ISREG(info.st_mode) || info.st_size <= 0) { errno = EINVAL; return -1; }
        image->count = 1; image->size = image->ends[0] = (uint64_t)info.st_size;
    }
    char first[768];
    if (partPath(image, 0, first, sizeof(first))) return -1;
    image->first_fd = open(first, O_RDONLY | O_BINARY);
    if (image->first_fd < 0) return -1;
    image->active_fd = image->first_fd; image->active_part = 0;
    return 0;
}
int usbcartImageFileRead(UsbCartImageFile *image, uint64_t offset, void *buffer, size_t size, UsbCartPhysicalRead physical_read) {
    if (image->first_fd < 0 || !physical_read || offset > image->size || size > image->size - offset) { errno = EINVAL; return -1; }
    unsigned part = 0;
    while (part < image->count && offset >= image->ends[part]) part++;
    unsigned char *out = buffer;
    while (size) {
        if (part >= image->count) { errno = EIO; return -1; }
        if (part != image->active_part) {
            if (image->active_fd >= 0 && image->active_fd != image->first_fd) close(image->active_fd);
            image->active_fd = -1;
            image->active_part = USBCART_MAX_IMAGE_PARTS;
            if (part == 0) image->active_fd = image->first_fd;
            else { char path[768]; if (partPath(image, part, path, sizeof(path))) return -1; image->active_fd = open(path, O_RDONLY | O_BINARY); }
            if (image->active_fd < 0) return -1;
            image->active_part = part;
        }
        uint64_t start = part ? image->ends[part - 1] : 0;
        size_t amount = size;
        if ((uint64_t)amount > image->ends[part] - offset) amount = (size_t)(image->ends[part] - offset);
        int64_t read_count = physical_read(image->active_fd, out, amount, offset - start);
        if (read_count <= 0 || (uint64_t)read_count > amount) { if (!read_count) errno = EIO; return -1; }
        out += read_count; offset += (uint64_t)read_count; size -= (size_t)read_count;
        if (offset == image->ends[part]) part++;
    }
    return 0;
}
