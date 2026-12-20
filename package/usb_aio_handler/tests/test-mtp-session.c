// SPDX-License-Identifier: GPL-3.0-or-later
/* Use only in the private tree created by run-mtp-session.sh. */
#include "buildconf.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mtp.h"
#include "mtp_module.h"
#include "mtp_constant.h"
#include "usb_gadget_fct.h"

extern mtp_ctx *mtp_context;
extern void mtp_module_bus_event(int evt);

enum fault { NONE, HOLD_STOP, HOLD_INIT, FAIL_INIT };
static enum fault fault;
static sem_t entered, release;
static atomic_int errors, callbacks, last_gen;
static usb_gadget endpoints;

static void wait_for(sem_t *sem)
{
    int rc;
    do { rc = sem_wait(sem); } while (rc && errno == EINTR);
    assert(!rc);
}

/* Do not open any USB endpoint. Everything above this layer (including the
 * worker, config parser, inotify watcher and shutdown handshake) is real. */
usb_gadget *__wrap_init_usb_mtp_gadget(mtp_ctx *ctx)
{
    assert(ctx == mtp_context);
    if (fault == HOLD_INIT) while (!shutdown_requested) usleep(1000);
    return fault == FAIL_INIT ? NULL : &endpoints;
}

int __wrap_handle_ffs_ep0(usb_gadget *g)
{
    assert(g == &endpoints);
    sem_post(&entered);
    if (fault == HOLD_STOP) wait_for(&release);
    else while (!shutdown_requested) usleep(1000);
    mtp_module_bus_event(1);
    return 0;
}

void __wrap_deinit_usb_mtp_gadget(usb_gadget *g)
{
    assert(g == &endpoints);
}

static void record(uf_event_sink_t *sink, usb_func_event_t evt)
{
    if (evt == UF_EVT_FATAL) errors++;
    last_gen = sink->gen;
    callbacks++;
}

static void lifecycle(void)
{
    uf_event_sink_t sink = {.emit = record, .id = USB_FUNC_MTP, .gen = 12};
    assert(!sem_init(&entered, 0, 0) && !sem_init(&release, 0, 0));
    fault = HOLD_STOP;
    assert(!mtp_ops.pre_start() && !mtp_ops.start(&sink));
    wait_for(&entered);
    mtp_ctx *old = mtp_context;
    sink.gen++;
    mtp_module_bus_event(0);
    assert(callbacks == 1 && last_gen == 12);
    mtp_ops.stop();
    assert(shutdown_requested && mtp_ops.pre_start() && mtp_ops.start(&sink));
    assert(mtp_context == old && callbacks == 1);
    sem_post(&release);
    for (int i = 0; i < 4000 && mtp_ops.pre_start(); i++) usleep(1000);
    assert(!mtp_ops.pre_start() && !mtp_context && !errors && callbacks == 1);
    puts("PASS timed-out worker retained its own context and event generation until reaped");

    fault = HOLD_INIT;
    assert(mtp_ops.start(&sink) && !mtp_context);
    fault = FAIL_INIT;
    assert(mtp_ops.start(&sink) && !mtp_context);
    fault = NONE;
    for (int i = 0; i < 3; ++i) {
        sink.gen++;
        assert(!mtp_ops.pre_start() && !mtp_ops.start(&sink));
        wait_for(&entered);
        mtp_module_bus_event(0);
        assert(last_gen == (int)sink.gen);
        mtp_ops.stop();
        assert(!mtp_context && !errors && callbacks == i + 2);
    }
    sem_destroy(&entered);
    sem_destroy(&release);
    puts("PASS late and failed descriptor setup rejected, three clean restarts");
}

static void card_record(const char *source)
{
    struct statx st;
    assert(!statx(AT_FDCWD, "sd", 0, STATX_MNT_ID, &st));
    FILE *f = fopen("mountinfo", "w");
    assert(f);
    if (source) fprintf(f, "%llu 0 0:0 / %s rw - vfat %s rw\n",
                         (unsigned long long)st.stx_mnt_id, MTP_SD_ROOT, source);
    assert(!fclose(f));
}

static mtp_ctx *volumes(int card)
{
    mtp_ctx *ctx = mtp_init_responder();
    assert(ctx && !mtp_load_volumes(ctx));
    assert((ctx->sd_fd >= 0) == card);
    assert((mtp_get_storage_id_by_name(ctx, "数据盘") != UINT32_MAX) == card);
    assert((mtp_get_storage_id_by_name(ctx, "数据盘素材") != UINT32_MAX) == card);
    assert((mtp_get_storage_id_by_name(ctx, "数据盘APP") != UINT32_MAX) == card);
    assert(mtp_get_storage_id_by_name(ctx, "系统") != UINT32_MAX);
    ctx->fs_db = init_fs_db(ctx);
    assert(ctx->fs_db);
    for (int i = 0; i < MAX_STORAGE_NB && ctx->storages[i].root_path; i++)
        assert(alloc_root_entry(ctx->fs_db, ctx->storages[i].storage_id));
    return ctx;
}

static void object(mtp_ctx *ctx, uint32_t id, const char *name, int accept)
{
    struct {
        MTP_PACKET_HEADER header;
        unsigned char body[128];
    } data = {.header = {.code = MTP_OPERATION_SEND_OBJECT_INFO}};
    data.header.length = sizeof(data);
    data.body[8] = 4;
    data.body[0x34] = strlen(name) + 1;
    for (size_t i = 0; name[i]; ++i) data.body[0x35 + 2*i] = name[i];
    uint32_t handle = 0;
    int code = parse_incoming_dataset(ctx, &data, sizeof(data), &handle, 0, id);
    if (!accept) {
        assert(code != MTP_RESPONSE_OK);
        return;
    }
    assert(code == MTP_RESPONSE_OK && handle);
    fs_entry *file = get_entry_by_handle(ctx->fs_db, handle);
    assert(file);
    int fd = entry_open(ctx->fs_db, file, O_WRONLY, 0);
    assert(fd >= 0 && write(fd, "test", 4) == 4 && !entry_close(ctx->fs_db, file));
}

static void storage(void)
{
    card_record(NULL);
    mtp_ctx *ctx = volumes(0);
    assert(!mtp_pin_path(ctx, strdup(MTP_SD_ROOT)));
    object(ctx, UINT32_MAX, "under", 0);
    mtp_deinit_responder(ctx);
    assert(!rename("umtprd_nosd.conf", "missing"));
    uf_event_sink_t sink = {.emit = record, .id = USB_FUNC_MTP, .gen = 4};
    assert(mtp_ops.start(&sink) && !mtp_context);
    assert(!rename("missing", "umtprd_nosd.conf"));
    card_record("/dev/mmcblk0p11");
    mtp_deinit_responder(volumes(0));
    assert(access("sd/under", F_OK) && !access("umtprd.conf", F_OK));
    puts("PASS stale legacy config ignored, missing selected config rejected, no lower-tree file");

    card_record("/dev/mmcblk0p4");
    mtp_deinit_responder(volumes(1));
    card_record("/dev/mmcblk0p1");
    ctx = volumes(1);
    uint32_t id = mtp_get_storage_id_by_name(ctx, "数据盘");
    object(ctx, id, "first", 1);
    object(ctx, mtp_get_storage_id_by_name(ctx, "数据盘素材"), "sample", 1);
    assert(!access("sd/first", F_OK) && !access("sd/assets/sample", F_OK));
    char *held = mtp_pin_path(ctx, strdup(MTP_SD_ROOT));
    assert(held && !rename("sd", "old") && !mkdir("sd", 0700));
    assert(!mtp_get_storage_root(ctx, id));
    object(ctx, id, "forbidden", 0);
    char name[128];
    assert(snprintf(name, sizeof(name), "%s/race", held) < (int)sizeof(name));
    int live = open(name, O_EXCL | O_CREAT | O_WRONLY, 0600);
    assert(live >= 0 && !close(live));
    free(held);
    assert(access("sd/race", F_OK) && !access("old/race", F_OK) && access("sd/forbidden", F_OK));
    mtp_deinit_responder(ctx);
    assert(!rmdir("sd") && !rename("old", "sd"));
    card_record(NULL);
    mtp_deinit_responder(volumes(0));
    puts("PASS p1/p4 volumes, object creation, stale card rejected, prepared path stayed on old directory");
}

int main(void)
{
    char *root = realpath("sd", NULL);
    assert(root && !setenv("TEST_SD_ROOT", root, 1));
    free(root);
    alarm(28);
    lifecycle();
    storage();
    puts("PASS");
    return 0;
}
