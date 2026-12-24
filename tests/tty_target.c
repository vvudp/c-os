#include <cos/memory.h>
#include <cos/tty.h>
#include <uapi/cos/syscall.h>

struct fake_serial {
    uint8_t input[TTY_RX_CAPACITY + 20];
    uint8_t output[16];
    size_t input_end;
    size_t input_position;
    size_t output_end;
    size_t budget;
    bool online;
};

static int64_t fake_receive(void *object, void *buffer, size_t length)
{
    struct fake_serial *serial = object;
    size_t available = serial->input_end - serial->input_position;
    if (length > available) {
        length = available;
    }
    memcpy(buffer, serial->input + serial->input_position, length);
    serial->input_position += length;
    return (int64_t)length;
}

static int64_t fake_transmit(void *object, const void *buffer, size_t length)
{
    struct fake_serial *serial = object;
    if (!serial->online) {
        return -COS_EIO;
    }
    if (length > serial->budget) {
        length = serial->budget;
    }
    memcpy(serial->output + serial->output_end, buffer, length);
    serial->output_end += length;
    serial->budget -= length;
    return (int64_t)length;
}

static uint16_t fake_status(void *object)
{
    struct fake_serial *serial = object;
    if (!serial->online) {
        return COS_POLLHUP;
    }
    return (serial->input_position < serial->input_end ? COS_POLLIN : 0) |
           (serial->budget != 0 ? COS_POLLOUT : 0);
}

bool tty_target_test(void)
{
    static const struct tty_transport transport = {
        .receive = fake_receive, .transmit = fake_transmit, .status = fake_status,
    };
    struct fake_serial serial = {.online = true};
    struct tty tty = {.transport = &transport, .context = &serial};
    const struct file_ops *ops = &tty_file_ops;
    uint8_t bytes[TTY_RX_CAPACITY];
    size_t offset = 0;
    if (ops->poll(&tty) != 0 || ops->read(&tty, &offset, bytes, 1) != -COS_EAGAIN) {
        return false;
    }

    serial.input_end = sizeof(serial.input);
    for (size_t i = 0; i < serial.input_end; ++i) {
        serial.input[i] = (uint8_t)(i % 251);
    }
    if (ops->poll(&tty) != COS_POLLIN || serial.input_position != TTY_RX_CAPACITY ||
        ops->read(&tty, &offset, bytes, 20) != 20 || memcmp(bytes, serial.input, 20) != 0 ||
        ops->poll(&tty) != COS_POLLIN || serial.input_position != serial.input_end) {
        return false;
    }
    serial.online = false;
    if (ops->poll(&tty) != (COS_POLLIN | COS_POLLHUP) ||
        ops->read(&tty, &offset, bytes, sizeof(bytes)) != (int64_t)sizeof(bytes) ||
        memcmp(bytes, serial.input + 20, sizeof(bytes)) != 0 ||
        ops->read(&tty, &offset, bytes, 1) != 0 || ops->poll(&tty) != COS_POLLHUP) {
        return false;
    }

    serial.online = true;
    serial.budget = 2;
    if (ops->write(&tty, &offset, "x\ny", 3, 0) != 2 ||
        serial.output_end != 2 || memcmp(serial.output, "x\r", 2) != 0 ||
        ops->write(&tty, &offset, "y", 1, 0) != -COS_EAGAIN) {
        return false;
    }
    serial.budget = 8;
    if (ops->poll(&tty) != COS_POLLOUT ||
        ops->write(&tty, &offset, "y\r", 2, 0) != 2 ||
        ops->write(&tty, &offset, "\n", 1, 0) != 1 ||
        serial.output_end != 6 || memcmp(serial.output, "x\r\ny\r\n", 6) != 0) {
        return false;
    }
    tty_reset(&tty);
    return ops->read(&tty, &offset, bytes, 1) == -COS_EAGAIN && offset == 0;
}
