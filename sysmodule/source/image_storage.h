#pragma once
#include <stdint.h>
#include <stddef.h>
#include "usbcart_image_path.h"

typedef int64_t (*UsbCartPhysicalRead)(int fd, void *buffer, size_t size, uint64_t offset);
typedef struct {
    int first_fd;
    int active_fd;
    unsigned active_part;
    unsigned count;
    uint64_t size;
    uint64_t ends[USBCART_MAX_IMAGE_PARTS];
    char path[768];
    char directory[768];
    UsbCartImageName naming;
} UsbCartImageFile;

int usbcartImageFileOpen(UsbCartImageFile *image, const char *path);
int usbcartImageFileRead(UsbCartImageFile *image, uint64_t offset, void *buffer, size_t size, UsbCartPhysicalRead physical_read);
void usbcartImageFileClose(UsbCartImageFile *image);
void usbcartImageFileForget(UsbCartImageFile *image);
