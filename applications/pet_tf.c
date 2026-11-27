#include "pet_tf.h"
#include "pet_record.h"

#include <board.h>
#include <dfs_file.h>
#include <finsh.h>

#define TF_DETECT GET_PIN(F, 3)

static struct rt_mutex card_lock;
static bool initialized, mounted, root_read;
static uint32_t sectors, sector_size;

extern void stm32_mmcsd_change(void);

static bool card_inserted(void)
{
    return rt_pin_read(TF_DETECT) == PIN_LOW;
}

static void mount_card(bool retry)
{
    if (mounted || !card_inserted()) return;

    rt_device_t card = rt_device_find("sd0");
    if (!card && retry) stm32_mmcsd_change();
    for (unsigned i = 0; !card && i < 60 && card_inserted(); ++i)
    {
        rt_thread_mdelay(20);
        card = rt_device_find("sd0");
    }
    if (!card) return;

    struct rt_device_blk_geometry geometry = {0};
    if (rt_device_control(card, RT_DEVICE_CTRL_BLK_GETGEOME, &geometry) == RT_EOK)
    {
        sectors = geometry.sector_count;
        sector_size = geometry.bytes_per_sector;
    }
    if (dfs_mount("sd0", "/", "elm", 0, RT_NULL) != 0) return;

    mounted = true;
    struct dfs_fd directory = {0};
    if (dfs_file_open(&directory, "/", O_RDONLY | O_DIRECTORY) == 0)
    {
        struct dirent entry;
        root_read = dfs_file_getdents(&directory, &entry, sizeof(entry)) >= 0;
        dfs_file_close(&directory);
    }
}

static int print_status(void)
{
    const bool inserted = card_inserted();
    const uint32_t capacity = (uint32_t)((uint64_t)sectors * sector_size / 1048576u);
    rt_kprintf("[tf] inserted=%u sd0=%u capacity_mib=%lu sector=%lu fat=%u root_read=%u\n",
               inserted, rt_device_find("sd0") != RT_NULL, (unsigned long)capacity,
               (unsigned long)sector_size, mounted && inserted, root_read && inserted);
    return mounted && inserted && root_read ? 0 : -1;
}

void pet_tf_init(void)
{
    rt_pin_mode(TF_DETECT, PIN_MODE_INPUT);
    if (rt_mutex_init(&card_lock, "tf-card", RT_IPC_FLAG_PRIO) != RT_EOK) return;

    rt_mutex_take(&card_lock, RT_WAITING_FOREVER);
    initialized = true;
    mount_card(false);
    print_status();
    rt_mutex_release(&card_lock);
}

static int read_sample(const char *path)
{
    if (!mounted || !card_inserted() || path[0] != '/') return -1;

    struct dfs_fd file = {0};
    if (dfs_file_open(&file, path, O_RDONLY) != 0)
    {
        rt_kprintf("[tf] cannot open file\n");
        return -1;
    }
    uint8_t data[512];
    int bytes = dfs_file_read(&file, data, sizeof(data));
    const unsigned long size = file.size;
    dfs_file_close(&file);
    if (bytes < 0)
    {
        rt_kprintf("[tf] file read failed\n");
        return -1;
    }
    rt_kprintf("[tf] file_bytes=%lu sample_bytes=%d crc32=%08lx\n",
               size, bytes, (unsigned long)pet_crc32(data, (unsigned)bytes));
    return 0;
}

static int tf(int argc, char **argv)
{
    if (!initialized || rt_mutex_take(&card_lock, rt_tick_from_millisecond(1500)) != RT_EOK)
        return -1;
    int result = -1;
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "status"))) result = print_status();
    else if (argc == 2 && !strcmp(argv[1], "mount"))
    {
        mount_card(true);
        result = print_status();
    }
    else if (argc == 3 && !strcmp(argv[1], "read")) result = read_sample(argv[2]);
    else rt_kprintf("tf status | tf mount | tf read /FILE.EXT\n");
    rt_mutex_release(&card_lock);
    return result;
}
MSH_CMD_EXPORT(tf, Inspect the TF card and read a file sample);
