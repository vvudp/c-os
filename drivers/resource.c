#include <cos/device.h>
#include <cos/ioremap.h>

static void release_mapping(void *data)
{
    iounmap(data);
}

volatile void *devres_ioremap(struct device *device, size_t index)
{
    const struct resource *resource = device_resource(device, RESOURCE_MMIO, index);
    if (resource == NULL || resource->length > SIZE_MAX) {
        return NULL;
    }
    volatile void *mapping = ioremap(resource->start, (size_t)resource->length);
    if (mapping != NULL && !devres_add(device, release_mapping, (void *)mapping)) {
        iounmap(mapping);
        return NULL;
    }
    return mapping;
}
