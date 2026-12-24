#ifndef COS_DEVICE_H
#define COS_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEVICE_NAME_MAX 64U

struct device;
struct driver;

enum device_result {
    DEVICE_OK,
    DEVICE_INVALID,
    DEVICE_EXISTS,
    DEVICE_NOT_FOUND,
    DEVICE_BUSY,
    DEVICE_NO_MEMORY,
    DEVICE_PROBE_FAILED,
    DEVICE_PROBE_DEFER,
};

enum resource_type {
    RESOURCE_MMIO,
    RESOURCE_IRQ,
};

struct resource {
    enum resource_type type;
    uint64_t start;
    uint64_t length;
};

/* Initialize core links to zero. Names, callbacks and descriptors remain
 * valid until successful unregister. Only the core modifies the links. */
struct bus {
    const char *name;
    bool (*match)(const struct device *device, const struct driver *driver);
    struct bus *next;
};

struct device_class {
    const char *name;
    struct device_class *next;
};

struct driver {
    const char *name;
    const char *compatible;
    struct bus *bus;
    enum device_result (*probe)(struct device *device);
    void (*remove)(struct device *device);
    struct driver *next;
};

struct device_spec {
    const char *name;
    const char *compatible;
    struct bus *bus;
    struct device_class *class;
    const struct resource *resources;
    size_t resource_count;
    void *platform_data;
};

enum device_event {
    DEVICE_ADDED,
    DEVICE_BOUND,
    DEVICE_PROBE_ERROR,
    DEVICE_DEFERRED,
    DEVICE_UNBOUND,
    DEVICE_REMOVED,
};

struct device_listener {
    void (*notify)(struct device *device, enum device_event event,
                   enum device_result result, void *context);
    void *context;
    struct device_listener *next;
};

/* Topology operations run synchronously in normal kernel thread context
 * with IRQs enabled. Lifecycle callbacks may sleep, but must not call or
 * wait for topology operations. See docs/DRIVERS.md for the callback contract. */
enum device_result bus_register(struct bus *bus);
enum device_result bus_unregister(struct bus *bus);
enum device_result device_class_register(struct device_class *class);
enum device_result device_class_unregister(struct device_class *class);
enum device_result driver_register(struct driver *driver);
enum device_result driver_unregister(struct driver *driver);
enum device_result device_listener_register(struct device_listener *listener);
enum device_result device_listener_unregister(struct device_listener *listener);

/* Success returns a caller reference in addition to the registration reference.
 * The spec's names and resources are copied. Platform data is borrowed. */
enum device_result device_register(const struct device_spec *spec, struct device **out);
enum device_result device_unregister(struct device *device);
enum device_result device_retry_deferred(void);

/* Get requires a live borrowed or owned reference. Class lookup returns an
 * owned reference to a registered device, which may be unbound. */
bool device_get(struct device *device);
void device_put(struct device *device);
struct device *device_class_find(const struct device_class *class, const char *name);
const char *device_name(const struct device *device);
const char *device_compatible(const struct device *device);
bool device_match_compatible(const struct device *device, const struct driver *driver);
const struct resource *device_resource(const struct device *device, enum resource_type type,
                                       size_t index);

/* Platform data is valid in match/probe/remove. Driver data is private to
 * probe/remove and cleared by the core after managed releases. */
void *device_platform_data(const struct device *device);
void device_set_drvdata(struct device *device, void *data);
void *device_get_drvdata(const struct device *device);

/* Probe only. A successful add transfers ownership to the binding. Release
 * actions run in reverse order after failed probe or after remove. */
bool devres_add(struct device *device, void (*release)(void *), void *data);
void *devres_alloc(struct device *device, size_t size);
volatile void *devres_ioremap(struct device *device, size_t index);

#endif
