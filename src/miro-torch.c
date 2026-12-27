#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

/* Sony Xperia Miro (ST23i) rear LED flash: LM3561 on I2C-0 addr 0x53 */
#define I2C_DEV         "/dev/i2c-0"
#define LM3561_ADDR     0x53
#define REG_TORCH_BR    0xA0
#define REG_CONFIG1     0xE0
#define GPIO_TORCH_EN   85
#define GPIO_FLASH_EN   84
#define STATE_FILE      "/tmp/miro-torch.state"

static int write_file(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    size_t n = strlen(val);
    ssize_t w = write(fd, val, n);
    int err = errno;
    close(fd);
    errno = err;
    return (w == (ssize_t)n) ? 0 : -1;
}

static int ensure_gpio_out(int pin) {
    char dir_path[64], val_path[64], num[16];
    snprintf(dir_path, sizeof(dir_path), "/sys/class/gpio/gpio%d/direction", pin);
    snprintf(val_path, sizeof(val_path), "/sys/class/gpio/gpio%d/value", pin);
    if (access(val_path, F_OK) != 0) {
        snprintf(num, sizeof(num), "%d", pin);
        if (write_file("/sys/class/gpio/export", num) < 0 && errno != EBUSY)
            return -1;
        for (int i = 0; i < 20 && access(dir_path, W_OK) != 0; i++)
            usleep(10000);
    }
    return write_file(dir_path, "out");
}

static int set_gpio(int pin, int high) {
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", pin);
    return write_file(path, high ? "1" : "0");
}

static int ensure_i2c_node(void) {
    if (access(I2C_DEV, F_OK) == 0)
        return 0;
    return mknod(I2C_DEV, S_IFCHR | 0660, makedev(89, 0));
}

static int smbus_read_byte(int fd, uint8_t reg, uint8_t *out) {
    union i2c_smbus_data data;
    struct i2c_smbus_ioctl_data args = {
        .read_write = I2C_SMBUS_READ,
        .command = reg,
        .size = I2C_SMBUS_BYTE_DATA,
        .data = &data,
    };
    if (ioctl(fd, I2C_SMBUS, &args) < 0)
        return -1;
    *out = data.byte;
    return 0;
}

static int smbus_write_byte(int fd, uint8_t reg, uint8_t val) {
    union i2c_smbus_data data;
    data.byte = val;
    struct i2c_smbus_ioctl_data args = {
        .read_write = I2C_SMBUS_WRITE,
        .command = reg,
        .size = I2C_SMBUS_BYTE_DATA,
        .data = &data,
    };
    return ioctl(fd, I2C_SMBUS, &args);
}

static int read_state(void) {
    int fd = open(STATE_FILE, O_RDONLY);
    if (fd < 0) return 0;
    char c = '0';
    ssize_t r = read(fd, &c, 1);
    close(fd);
    return (r == 1 && c == '1') ? 1 : 0;
}

static void save_state(int on) {
    int fd = open(STATE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        ssize_t w = write(fd, on ? "1\n" : "0\n", 2);
        (void)w;
        close(fd);
    }
}

static int apply_torch(int on) {
    if (ensure_i2c_node() < 0) {
        perror("mknod " I2C_DEV);
        return 1;
    }
    int fd = open(I2C_DEV, O_RDWR);
    if (fd < 0) {
        perror("open " I2C_DEV);
        return 1;
    }
    if (ioctl(fd, I2C_SLAVE_FORCE, LM3561_ADDR) < 0) {
        perror("I2C_SLAVE_FORCE 0x53");
        close(fd);
        return 1;
    }
    if (ensure_gpio_out(GPIO_TORCH_EN) < 0) {
        perror("gpio 85");
        close(fd);
        return 1;
    }
    if (ensure_gpio_out(GPIO_FLASH_EN) < 0) {
        perror("gpio 84");
        close(fd);
        return 1;
    }

    if (on) {
        /* Set safe medium torch brightness (0x03) and enable HW Torch + STROBE input */
        uint8_t cur = 0;
        if (smbus_read_byte(fd, REG_TORCH_BR, &cur) == 0) {
            uint8_t next = (uint8_t)((cur & ~0x07u) | 0x03u);
            if (smbus_write_byte(fd, REG_TORCH_BR, next) < 0) {
                perror("i2c write TORCH_BR");
                close(fd);
                return 1;
            }
        }
        cur = 0;
        if (smbus_read_byte(fd, REG_CONFIG1, &cur) < 0) {
            perror("i2c read CONFIG1");
            close(fd);
            return 1;
        }
        if (smbus_write_byte(fd, REG_CONFIG1, (uint8_t)(cur | 0x84u)) < 0) {
            perror("i2c write CONFIG1 on");
            close(fd);
            return 1;
        }
        set_gpio(GPIO_FLASH_EN, 0);
        if (set_gpio(GPIO_TORCH_EN, 1) < 0) {
            perror("gpio 85 high");
            close(fd);
            return 1;
        }
    } else {
        set_gpio(GPIO_TORCH_EN, 0);
        set_gpio(GPIO_FLASH_EN, 0);
        if (smbus_write_byte(fd, REG_CONFIG1, 0x6Au) < 0) {
            perror("i2c write CONFIG1 off");
            close(fd);
            return 1;
        }
    }

    close(fd);
    save_state(on);
    return 0;
}

int main(int argc, char **argv) {
    const char *cmd = (argc > 1) ? argv[1] : "toggle";

    if (strcmp(cmd, "status") == 0) {
        puts(read_state() ? "on" : "off");
        return 0;
    }

    int target = -1;
    if (strcmp(cmd, "on") == 0) target = 1;
    else if (strcmp(cmd, "off") == 0) target = 0;
    else if (strcmp(cmd, "toggle") == 0) target = !read_state();
    else {
        fprintf(stderr, "Usage: miro-torch [on|off|toggle|status]\n");
        return 2;
    }

    if (setuid(0) < 0) {
        perror("setuid(0)");
        return 1;
    }

    int rc = apply_torch(target);
    if (rc == 0)
        puts(target ? "on" : "off");
    return rc;
}
