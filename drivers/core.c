#include <cos/device.h>
#include <cos/heap.h>
#include <cos/memory.h>
#include <cos/spinlock.h>
#include <cos/sync.h>
#include <limits.h>

struct managed_resource {
    struct managed_resource *next;
    void (*release)(void *);
    void *data;
};

struct device {
    struct device *next;
    atomic_uint refs;
    struct bus *bus;
    struct device_class *class;
    struct driver *driver;
    struct driver *deferred;
    struct managed_resource *managed;
    void *platform_data;
    void *driver_data;
    bool probing;
    char name[DEVICE_NAME_MAX];
    char compatible[DEVICE_NAME_MAX];
    size_t resource_count;
    struct resource resources[];
};

/* Lifecycle operations own topology_lock from publication through callbacks.
 * registry_lock only publishes/removes devices for concurrent class lookup. */
static struct mutex topology_lock;
static struct spinlock registry_lock;
static struct bus *buses;
static struct device_class *classes;
static struct driver *drivers;
static struct device_listener *listeners;
static struct device *devices;

static bool topology_enter(void)
{
    bool enabled = irq_local_save();
    irq_local_restore(enabled);
    return enabled && mutex_lock(&topology_lock);
}

static bool valid_name(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    for (size_t i = 1; i < DEVICE_NAME_MAX; ++i) {
        if (name[i] == '\0') {
            return true;
        }
    }
    return false;
}

static bool same_name(const char *left, const char *right)
{
    while (*left != '\0' && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

static bool bus_registered(const struct bus *bus)
{
    for (const struct bus *entry = buses; entry != NULL; entry = entry->next) {
        if (entry == bus) {
            return true;
        }
    }
    return false;
}

static bool class_registered(const struct device_class *class)
{
    for (const struct device_class *entry = classes; entry != NULL; entry = entry->next) {
        if (entry == class) {
            return true;
        }
    }
    return false;
}

enum device_result bus_register(struct bus *bus)
{
    if (bus == NULL || !valid_name(bus->name) || bus->match == NULL) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    enum device_result result = DEVICE_OK;
    for (const struct bus *entry = buses; entry != NULL; entry = entry->next) {
        if (entry == bus || same_name(entry->name, bus->name)) {
            result = DEVICE_EXISTS;
            break;
        }
    }
    if (result == DEVICE_OK) {
        bus->next = buses;
        buses = bus;
    }
    mutex_unlock(&topology_lock);
    return result;
}

enum device_result bus_unregister(struct bus *bus)
{
    if (bus == NULL) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    enum device_result result = DEVICE_NOT_FOUND;
    struct bus **link = &buses;
    while (*link != NULL && *link != bus) {
        link = &(*link)->next;
    }
    if (*link == bus) {
        result = DEVICE_OK;
        for (const struct device *entry = devices; entry != NULL; entry = entry->next) {
            if (entry->bus == bus) {
                result = DEVICE_BUSY;
                break;
            }
        }
        for (const struct driver *entry = drivers; entry != NULL; entry = entry->next) {
            if (entry->bus == bus) {
                result = DEVICE_BUSY;
                break;
            }
        }
        if (result == DEVICE_OK) {
            *link = bus->next;
            bus->next = NULL;
        }
    }
    mutex_unlock(&topology_lock);
    return result;
}

enum device_result device_class_register(struct device_class *class)
{
    if (class == NULL || !valid_name(class->name)) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    enum device_result result = DEVICE_OK;
    for (const struct device_class *entry = classes; entry != NULL; entry = entry->next) {
        if (entry == class || same_name(entry->name, class->name)) {
            result = DEVICE_EXISTS;
            break;
        }
    }
    if (result == DEVICE_OK) {
        class->next = classes;
        classes = class;
    }
    mutex_unlock(&topology_lock);
    return result;
}

enum device_result device_class_unregister(struct device_class *class)
{
    if (class == NULL) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    enum device_result result = DEVICE_NOT_FOUND;
    struct device_class **link = &classes;
    while (*link != NULL && *link != class) {
        link = &(*link)->next;
    }
    if (*link == class) {
        result = DEVICE_OK;
        for (const struct device *entry = devices; entry != NULL; entry = entry->next) {
            if (entry->class == class) {
                result = DEVICE_BUSY;
                break;
            }
        }
        if (result == DEVICE_OK) {
            *link = class->next;
            class->next = NULL;
        }
    }
    mutex_unlock(&topology_lock);
    return result;
}

enum device_result device_listener_register(struct device_listener *listener)
{
    if (listener == NULL || listener->notify == NULL) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    for (const struct device_listener *entry = listeners; entry != NULL; entry = entry->next) {
        if (entry == listener) {
            mutex_unlock(&topology_lock);
            return DEVICE_EXISTS;
        }
    }
    listener->next = listeners;
    listeners = listener;
    mutex_unlock(&topology_lock);
    return DEVICE_OK;
}

enum device_result device_listener_unregister(struct device_listener *listener)
{
    if (listener == NULL) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    struct device_listener **link = &listeners;
    while (*link != NULL && *link != listener) {
        link = &(*link)->next;
    }
    enum device_result result = DEVICE_NOT_FOUND;
    if (*link == listener) {
        *link = listener->next;
        listener->next = NULL;
        result = DEVICE_OK;
    }
    mutex_unlock(&topology_lock);
    return result;
}

static void notify(struct device *device, enum device_event event, enum device_result result)
{
    for (const struct device_listener *entry = listeners; entry != NULL; entry = entry->next) {
        entry->notify(device, event, result, entry->context);
    }
}

static void release_managed(struct device *device)
{
    while (device->managed != NULL) {
        struct managed_resource *entry = device->managed;
        device->managed = entry->next;
        entry->release(entry->data);
        kfree(entry);
    }
    device->driver_data = NULL;
}

/* True means bound or deferred, so this scan should stop. */
static bool try_probe(struct device *device, struct driver *driver)
{
    if (driver->bus != device->bus || !device->bus->match(device, driver)) {
        return false;
    }

    device->probing = true;
    enum device_result result = driver->probe(device);
    device->probing = false;
    if (result == DEVICE_OK) {
        device->driver = driver;
        notify(device, DEVICE_BOUND, DEVICE_OK);
        return true;
    }

    release_managed(device);
    if (result == DEVICE_PROBE_DEFER) {
        device->deferred = driver;
        notify(device, DEVICE_DEFERRED, result);
        return true;
    }
    notify(device, DEVICE_PROBE_ERROR, result);
    return false;
}

static void bind_device(struct device *device, const struct driver *skip)
{
    for (struct driver *driver = drivers; driver != NULL; driver = driver->next) {
        if (driver != skip && try_probe(device, driver)) {
            break;
        }
    }
}

static void unbind_device(struct device *device)
{
    struct driver *driver = device->driver;
    if (driver == NULL) {
        return;
    }
    if (driver->remove != NULL) {
        driver->remove(device);
    }
    release_managed(device);
    device->driver = NULL;
    notify(device, DEVICE_UNBOUND, DEVICE_OK);
}

enum device_result driver_register(struct driver *driver)
{
    if (driver == NULL || !valid_name(driver->name) || driver->probe == NULL ||
        (driver->compatible != NULL && !valid_name(driver->compatible))) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    if (!bus_registered(driver->bus)) {
        mutex_unlock(&topology_lock);
        return DEVICE_NOT_FOUND;
    }
    for (const struct driver *entry = drivers; entry != NULL; entry = entry->next) {
        if (entry == driver ||
            (entry->bus == driver->bus && same_name(entry->name, driver->name))) {
            mutex_unlock(&topology_lock);
            return DEVICE_EXISTS;
        }
    }
    driver->next = drivers;
    drivers = driver;
    for (struct device *device = devices; device != NULL; device = device->next) {
        if (device->driver == NULL && device->deferred == NULL) {
            try_probe(device, driver);
        }
    }
    mutex_unlock(&topology_lock);
    return DEVICE_OK;
}

enum device_result driver_unregister(struct driver *driver)
{
    if (driver == NULL) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    struct driver **link = &drivers;
    while (*link != NULL && *link != driver) {
        link = &(*link)->next;
    }
    if (*link == NULL) {
        mutex_unlock(&topology_lock);
        return DEVICE_NOT_FOUND;
    }
    *link = driver->next;
    driver->next = NULL;
    for (struct device *device = devices; device != NULL; device = device->next) {
        if (device->driver == driver || device->deferred == driver) {
            device->deferred = NULL;
            unbind_device(device);
            bind_device(device, NULL);
        }
    }
    mutex_unlock(&topology_lock);
    return DEVICE_OK;
}

static bool valid_resources(const struct device_spec *spec)
{
    if (spec->resource_count > (SIZE_MAX - sizeof(struct device)) / sizeof(struct resource) ||
        (spec->resource_count != 0 && spec->resources == NULL)) {
        return false;
    }
    for (size_t i = 0; i < spec->resource_count; ++i) {
        const struct resource *r = &spec->resources[i];
        if ((r->type != RESOURCE_MMIO && r->type != RESOURCE_IRQ) ||
            r->length == 0 || r->length - 1 > UINT64_MAX - r->start) {
            return false;
        }
    }
    return true;
}

static struct device *allocate_device(const struct device_spec *spec)
{
    size_t bytes = spec->resource_count * sizeof(struct resource);
    struct device *device = kmalloc(sizeof(*device) + bytes);
    if (device == NULL) {
        return NULL;
    }
    *device = (struct device){.bus = spec->bus, .class = spec->class,
                              .platform_data = spec->platform_data,
                              .resource_count = spec->resource_count};
    atomic_init(&device->refs, 2);
    for (size_t i = 0; spec->name[i] != '\0'; ++i) {
        device->name[i] = spec->name[i];
    }
    for (size_t i = 0; spec->compatible[i] != '\0'; ++i) {
        device->compatible[i] = spec->compatible[i];
    }
    if (bytes != 0) {
        memcpy(device->resources, spec->resources, bytes);
    }
    return device;
}

enum device_result device_register(const struct device_spec *spec, struct device **out)
{
    if (out == NULL) {
        return DEVICE_INVALID;
    }
    *out = NULL;
    if (spec == NULL || !valid_name(spec->name) || !valid_name(spec->compatible) ||
        !valid_resources(spec)) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    if (!bus_registered(spec->bus) || (spec->class != NULL && !class_registered(spec->class))) {
        mutex_unlock(&topology_lock);
        return DEVICE_NOT_FOUND;
    }
    for (const struct device *entry = devices; entry != NULL; entry = entry->next) {
        if ((entry->bus == spec->bus || (spec->class != NULL && entry->class == spec->class)) &&
            same_name(entry->name, spec->name)) {
            mutex_unlock(&topology_lock);
            return DEVICE_EXISTS;
        }
    }
    struct device *device = allocate_device(spec);
    if (device == NULL) {
        mutex_unlock(&topology_lock);
        return DEVICE_NO_MEMORY;
    }

    bool enabled = spin_lock_irqsave(&registry_lock);
    device->next = devices;
    devices = device;
    spin_unlock_irqrestore(&registry_lock, enabled);
    notify(device, DEVICE_ADDED, DEVICE_OK);
    bind_device(device, NULL);
    *out = device;
    mutex_unlock(&topology_lock);
    return DEVICE_OK;
}

enum device_result device_unregister(struct device *device)
{
    if (device == NULL) {
        return DEVICE_INVALID;
    }
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    struct device **link = &devices;
    while (*link != NULL && *link != device) {
        link = &(*link)->next;
    }
    if (*link == NULL) {
        mutex_unlock(&topology_lock);
        return DEVICE_NOT_FOUND;
    }

    bool enabled = spin_lock_irqsave(&registry_lock);
    *link = device->next;
    spin_unlock_irqrestore(&registry_lock, enabled);
    device->next = NULL;
    device->deferred = NULL;
    unbind_device(device);
    device->platform_data = NULL;
    notify(device, DEVICE_REMOVED, DEVICE_OK);
    mutex_unlock(&topology_lock);
    device_put(device);
    return DEVICE_OK;
}

enum device_result device_retry_deferred(void)
{
    if (!topology_enter()) {
        return DEVICE_BUSY;
    }
    for (struct device *device = devices; device != NULL; device = device->next) {
        struct driver *driver = device->deferred;
        if (driver != NULL) {
            device->deferred = NULL;
            if (!try_probe(device, driver)) {
                bind_device(device, driver);
            }
        }
    }
    mutex_unlock(&topology_lock);
    return DEVICE_OK;
}

bool device_get(struct device *device)
{
    unsigned int refs = atomic_load_explicit(&device->refs, memory_order_relaxed);
    while (refs != 0 && refs != UINT_MAX) {
        if (atomic_compare_exchange_weak_explicit(&device->refs, &refs, refs + 1,
                                                  memory_order_relaxed, memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

void device_put(struct device *device)
{
    if (device != NULL && atomic_fetch_sub_explicit(&device->refs, 1, memory_order_acq_rel) == 1) {
        kfree(device);
    }
}

struct device *device_class_find(const struct device_class *class, const char *name)
{
    if (class == NULL || !valid_name(name)) {
        return NULL;
    }
    struct device *found = NULL;
    bool enabled = spin_lock_irqsave(&registry_lock);
    for (struct device *entry = devices; entry != NULL; entry = entry->next) {
        if (entry->class == class && same_name(entry->name, name) && device_get(entry)) {
            found = entry;
            break;
        }
    }
    spin_unlock_irqrestore(&registry_lock, enabled);
    return found;
}

const char *device_name(const struct device *device)
{
    return device->name;
}

const char *device_compatible(const struct device *device)
{
    return device->compatible;
}

bool device_match_compatible(const struct device *device, const struct driver *driver)
{
    return driver->compatible != NULL && same_name(device->compatible, driver->compatible);
}

const struct resource *device_resource(const struct device *device, enum resource_type type,
                                       size_t index)
{
    for (size_t i = 0; i < device->resource_count; ++i) {
        if (device->resources[i].type == type && index-- == 0) {
            return &device->resources[i];
        }
    }
    return NULL;
}

void *device_platform_data(const struct device *device)
{
    return device->platform_data;
}

void device_set_drvdata(struct device *device, void *data)
{
    device->driver_data = data;
}

void *device_get_drvdata(const struct device *device)
{
    return device->driver_data;
}

bool devres_add(struct device *device, void (*release)(void *), void *data)
{
    if (!device->probing || release == NULL) {
        return false;
    }
    struct managed_resource *entry = kmalloc(sizeof(*entry));
    if (entry == NULL) {
        return false;
    }
    *entry = (struct managed_resource){.next = device->managed, .release = release, .data = data};
    device->managed = entry;
    return true;
}

static void release_allocation(void *data)
{
    kfree(data);
}

void *devres_alloc(struct device *device, size_t size)
{
    void *data = kmalloc(size);
    if (data != NULL && !devres_add(device, release_allocation, data)) {
        kfree(data);
        return NULL;
    }
    return data;
}
