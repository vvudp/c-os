#include <cos/device.h>
#include <cos/heap.h>
#include <cos/irq.h>

struct fixture {
    enum device_result probe_result;
    enum device_event events[16];
    size_t event_count;
    unsigned int probes;
    unsigned int removes;
    unsigned int release_order;
    bool valid;
};

static bool irq_enabled(void)
{
    bool enabled = irq_local_save();
    irq_local_restore(enabled);
    return enabled;
}

static void release_first(void *data)
{
    struct fixture *fixture = data;
    fixture->valid &= irq_enabled();
    fixture->release_order = fixture->release_order * 10 + 1;
}

static void release_second(void *data)
{
    struct fixture *fixture = data;
    fixture->release_order = fixture->release_order * 10 + 2;
}

static enum device_result probe(struct device *device)
{
    struct fixture *fixture = device_platform_data(device);
    ++fixture->probes;
    const struct resource *irq = device_resource(device, RESOURCE_IRQ, 0);
    fixture->valid &= irq_enabled() && device_get_drvdata(device) == NULL && irq != NULL &&
                      irq->start == 7 && irq->length == 1 &&
                      device_resource(device, RESOURCE_IRQ, 1) == NULL;
    device_set_drvdata(device, fixture);
    if (devres_alloc(device, 16) == NULL || !devres_add(device, release_first, fixture) ||
        !devres_add(device, release_second, fixture)) {
        fixture->valid = false;
        return DEVICE_NO_MEMORY;
    }
    return fixture->probe_result;
}

static void remove_device(struct device *device)
{
    struct fixture *fixture = device_platform_data(device);
    fixture->valid &= irq_enabled() && device_get_drvdata(device) == fixture;
    ++fixture->removes;
    fixture->release_order = 3;
}

static void event(struct device *device, enum device_event event_id,
                  enum device_result result, void *context)
{
    struct fixture *fixture = context;
    if (fixture->event_count >= sizeof(fixture->events) / sizeof(fixture->events[0])) {
        fixture->valid = false;
        return;
    }
    fixture->events[fixture->event_count++] = event_id;
    fixture->valid &= irq_enabled() && device_name(device)[0] == 'v' &&
                      device_retry_deferred() == DEVICE_BUSY;
    if (event_id == DEVICE_DEFERRED || event_id == DEVICE_PROBE_ERROR) {
        fixture->valid &= result == fixture->probe_result && fixture->release_order == 21;
    } else {
        fixture->valid &= result == DEVICE_OK;
    }
}

bool device_target_test(void)
{
    struct heap_stats before;
    struct heap_stats after;
    kheap_read_stats(&before);
    struct fixture fixture = {.valid = true, .probe_result = DEVICE_PROBE_FAILED};
    struct bus bus = {.name = "test-bus", .match = device_match_compatible};
    struct bus duplicate_bus = bus;
    struct device_class class = {.name = "test-class"};
    struct device_class duplicate_class = class;
    struct driver driver = {.name = "test-driver", .compatible = "test,unit", .bus = &bus,
                            .probe = probe, .remove = remove_device};
    struct driver duplicate_driver = driver;
    struct device_listener listener = {.notify = event, .context = &fixture};
    struct resource resource = {.type = RESOURCE_IRQ, .start = UINT64_MAX, .length = 2};
    char name[] = "virtual0";
    struct device_spec spec = {.name = name, .compatible = "test,unit", .bus = &bus, .class = &class,
                               .resources = &resource, .resource_count = 1,
                               .platform_data = &fixture};
    struct device *first;
    struct device *second;
    struct device *unused;
    if (driver_register(&driver) != DEVICE_NOT_FOUND || bus_register(&bus) != DEVICE_OK ||
        bus_register(&duplicate_bus) != DEVICE_EXISTS ||
        device_class_register(&class) != DEVICE_OK ||
        device_class_register(&duplicate_class) != DEVICE_EXISTS ||
        device_listener_register(&listener) != DEVICE_OK ||
        device_listener_register(&listener) != DEVICE_EXISTS ||
        device_register(&spec, &unused) != DEVICE_INVALID) {
        return false;
    }
    resource.start = 7;
    resource.length = 1;
    if (device_register(&spec, &first) != DEVICE_OK || fixture.probes != 0 ||
        device_register(&spec, &unused) != DEVICE_EXISTS ||
        bus_unregister(&bus) != DEVICE_BUSY || device_class_unregister(&class) != DEVICE_BUSY) {
        return false;
    }

    /* Device first. Probe failure leaves the published device unbound. */
    resource.start = 8;
    name[0] = 'x';
    struct device *held = device_class_find(&class, "virtual0");
    if (held != first || driver_register(&driver) != DEVICE_OK ||
        driver_register(&duplicate_driver) != DEVICE_EXISTS ||
        fixture.probes != 1 || fixture.removes != 0 || fixture.release_order != 21 ||
        device_unregister(first) != DEVICE_OK ||
        device_unregister(first) != DEVICE_NOT_FOUND ||
        device_class_find(&class, "virtual0") != NULL) {
        return false;
    }
    device_put(first);
    bool retained = device_name(held)[0] == 'v' && device_resource(held, RESOURCE_IRQ, 0)->start == 7;
    device_put(held);
    if (!retained) {
        return false;
    }

    /* Driver first. Retry explicitly, including a repeated defer. */
    fixture.probe_result = DEVICE_PROBE_DEFER;
    fixture.release_order = 0;
    name[0] = 'v';
    resource.start = 7;
    if (device_register(&spec, &second) != DEVICE_OK || fixture.probes != 2 ||
        fixture.release_order != 21 || fixture.removes != 0) {
        return false;
    }
    fixture.release_order = 0;
    if (device_retry_deferred() != DEVICE_OK || fixture.probes != 3 ||
        fixture.release_order != 21) {
        return false;
    }
    fixture.probe_result = DEVICE_OK;
    fixture.release_order = 0;
    if (device_retry_deferred() != DEVICE_OK || device_retry_deferred() != DEVICE_OK ||
        fixture.probes != 4 || fixture.release_order != 0 ||
        driver_unregister(&driver) != DEVICE_OK || fixture.release_order != 321 ||
        fixture.removes != 1 || driver_register(&driver) != DEVICE_OK || fixture.probes != 5 ||
        device_unregister(second) != DEVICE_OK || fixture.release_order != 321 ||
        fixture.removes != 2) {
        return false;
    }
    device_put(second);

    /* Cancelling a deferred device removes its retry entry and skips remove. */
    fixture.probe_result = DEVICE_PROBE_DEFER;
    fixture.release_order = 0;
    if (device_register(&spec, &second) != DEVICE_OK || fixture.release_order != 21 ||
        device_unregister(second) != DEVICE_OK || device_retry_deferred() != DEVICE_OK ||
        fixture.probes != 6 || fixture.removes != 2 ||
        device_class_unregister(&class) != DEVICE_OK ||
        driver_unregister(&driver) != DEVICE_OK || bus_unregister(&bus) != DEVICE_OK ||
        device_listener_unregister(&listener) != DEVICE_OK) {
        return false;
    }
    device_put(second);
    kheap_read_stats(&after);

    const enum device_event expected[] = {
        DEVICE_ADDED, DEVICE_PROBE_ERROR, DEVICE_REMOVED, DEVICE_ADDED, DEVICE_DEFERRED,
        DEVICE_DEFERRED, DEVICE_BOUND, DEVICE_UNBOUND, DEVICE_BOUND, DEVICE_UNBOUND, DEVICE_REMOVED,
        DEVICE_ADDED, DEVICE_DEFERRED, DEVICE_REMOVED,
    };
    if (!fixture.valid || fixture.event_count != sizeof(expected) / sizeof(expected[0]) ||
        before.live_objects != after.live_objects || before.live_bytes != after.live_bytes) {
        return false;
    }
    for (size_t i = 0; i < fixture.event_count; ++i) {
        if (fixture.events[i] != expected[i]) {
            return false;
        }
    }
    return true;
}
