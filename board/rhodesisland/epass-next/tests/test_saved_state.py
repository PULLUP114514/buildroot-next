"""Run on a patched applications tree, or set TEST_DIR and CC to export binaries."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def function(source, name):
    start = source.index(name)
    return source[start:source.index('\n}', start) + 2] + '\n'


apps = Path(sys.argv[1]).resolve() / 'applications'
games = (apps / 'classic_games/src/main.c').read_text()
reader = apps / 'ebook_reader/src'
reader_h = (reader / 'reader/reader.h').read_text()
reader_c = (reader / 'reader/reader.c').read_text()
ui = (reader / 'ui/ui.c').read_text()
music = apps / 'music_player'
code = r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#define CG_GAME_COUNT 4
#define epass_data_path(path,n,name) snprintf(path, n, "%s", name)
#define state_path(doc,path) strcpy(path, "reading")
#define lv_msgbox_create(...) NULL
#define lv_obj_set_style_text_font(...)
#define lv_obj_set_width(...)
#define lv_msgbox_add_title(...)
#define lv_msgbox_add_text(...)
#define lv_label_set_text(...)
#define close_msgbox(...)
#define render_reader(ui) ((ui)->view = VIEW_READER)
enum { VIEW_READER, VIEW_SAVE_FAILED, VIEW_EXIT_CONFIRM, MEDIA_TAP, MEDIA_HOLD };
static int fault;
static int check_sync(int fd)
{
    if(fault == 1) { errno = ENOSPC; return -1; }
    return fsync(fd);
}
static int check_rename(const char *a, const char *b)
{
    if(fault == 2) { errno = EIO; return -1; }
    if(fault == 3) { assert(!rename(a, "interrupted")); _exit(7); }
    return rename(a, b);
}
#define fsync check_sync
#define rename check_rename
""" + reader_h[reader_h.index('#include <stdbool.h>'):reader_h.index('bool ebook_load_document')] + r"""
typedef struct {
    ebook_document_t *document;
    ebook_state_t *state;
    int view;
    bool retry_exit, should_exit;
    void *msgbox;
} ebook_ui_t;
""" + function(games, 'static void save_scores(') + function(reader_c, 'bool ebook_state_save(') + \
    function(ui, 'bool ebook_ui_save_position(') + function(ui, 'static bool save_or_warn(') + r"""
static void respond(ebook_ui_t *ui, int action)
{
    if (false) {
""" + ui[ui.index('    } else if(ui->view == VIEW_EXIT_CONFIRM ||'):ui.index('bool ebook_ui_should_exit')] + r"""
static void expect(const char *file, const char *contents)
{
    FILE *f = fopen(file, "r");
    char buffer[512] = {0};
    assert(f && fread(buffer, 1, sizeof(buffer)-1, f) > 0);
    assert(strstr(buffer, contents) && !fclose(f));
}
int main(void)
{
    char dir[] = "/tmp/epass-save-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    size_t pages[] = {0, 345};
    ebook_document_t doc = {.page_count=2, .pages=pages};
    ebook_state_t state = {0};
    ebook_ui_t ui = {.document=&doc, .state=&state};
    save_scores((int[]){1,2,3,4});
    assert(ebook_ui_save_position(&ui));
    state.bookmark_count = 1;
    state.bookmarks[0].offset = 345;
    strcpy(state.bookmarks[0].summary, "page");
    doc.current_page = 1;
    for(fault=1; fault<=2; ++fault) {
        save_scores((int[]){9,2,3,4});
        expect("scores", "1\n2\n3\n4\n");
        assert(!save_or_warn(&ui, false) && ui.view==VIEW_SAVE_FAILED);
        respond(&ui, MEDIA_HOLD);
        assert(ui.view==VIEW_READER && !ui.should_exit);
        ui.view=VIEW_EXIT_CONFIRM;
        respond(&ui, MEDIA_TAP);
        assert(!ui.should_exit && ui.view==VIEW_SAVE_FAILED && ui.retry_exit);
        expect("reading", "position=0\n");
    }
    pid_t child = fork();
    assert(child >= 0);
    if(!child) { save_scores((int[]){9,2,3,4}); _exit(1); }
    int status;
    assert(waitpid(child, &status, 0)==child && WIFEXITED(status) && WEXITSTATUS(status)==7);
    expect("scores", "1\n2\n3\n4\n");
    fault=0;
    respond(&ui, MEDIA_TAP);
    assert(ui.should_exit);
    expect("reading", "position=345\n");
    expect("reading", "bookmark=345|page\n");
    save_scores((int[]){9,2,3,4});
    expect("scores", "9\n2\n3\n4\n");
    assert(!unlink("scores") && !unlink("reading"));
    assert(!unlink("interrupted") && !chdir("/") && !rmdir(dir));
    puts("fsync, rename and interruption preserve prior records, retry saves position, bookmark and all four scores");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    out = Path(os.environ.get('TEST_DIR', tmp)).resolve()
    (Path(tmp) / 'save.c').write_text(code)
    cc = [*shlex.split(os.environ.get('CC', 'cc')), '-O2']
    subprocess.run([*cc, Path(tmp) / 'save.c', '-o', out / 'save'], check=True)
    subprocess.run([*cc, '-I', music / 'src', music / 'tests/test_metadata.c',
                    music / 'src/metadata.c', music / 'src/metadata_lyrics.c',
                    '-o', out / 'metadata'], check=True)
    if 'TEST_DIR' not in os.environ:
        for name in ('save', 'metadata'):
            subprocess.run([out / name], check=True, cwd=tmp, timeout=10)
            print(name, 'passed')
