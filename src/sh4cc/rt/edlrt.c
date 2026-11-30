/* Runtime for programs run by Edelweiss: edl_entry builds argc/argv, calls main and
 * provides open/read/write/close/exit on top of the host services.
 *
 * Under the Toybox shell: arguments, console and all file access use the shell services
 * (staged native I/O, 8.3 names, installed modules write-protected). Relative paths are
 * resolved by the shell; a bare name that does not exist there is also looked up next to
 * the payload, so "edlrt.obj" is found from any directory.
 *
 * From the Edelweiss menu: arguments are read from a text file next to the payload with the
 * extension .arg (sh4cc.edl -> sh4cc.arg), files use native calls, relative paths are
 * relative to the payload's directory.
 */
struct edl_event
{
    int key;
    int x;
    int y;
};
struct edl_api
{
    int magic;
    int version;
    int size;
    int width;
    int height;
    int syscall_dispatcher;
    char *image_path;
    int rect;
    void (*text)(int x, int y, int color, char *s);
    int blit;
    void (*present)(void);
    int (*wait)(struct edl_event *event);
    int scan;
    int metadata;
    int (*read_file)(char *path, int offset, char *buffer, int size);
    int (*os_call)(int id, int a, int b, int c, int d);
    int launch;
    int arena_start;
    int arena_end;
    int stack_start;
    int stack_end;
    int status;
    int wait_timeout;
    /* Toybox shell extension, present when size >= 156 */
    int shell_magic;
    int shell_version;
    char *command;
    int argc;
    char **argv;
    char *cwd;
    int (*console_write)(char *bytes, int length);
    int read_key;
    int (*resolve_path)(char *given, char *out);
    int (*file_size)(char *path);
    int list_dir;
    int (*file_write)(char *path, int offset, char *bytes, int length, int flags);
    int (*file_delete)(char *path);
    int file_rename;
    int file_create;
    int tty_size;
};

#define PATH_LIMIT 256
#define FILE_LIMIT 8
#define ARGUMENT_LIMIT 40
#define ARGUMENT_TEXT 1024
#define COLUMNS 60
#define SHELL_CREATE_TRUNCATE 3

static struct edl_api *host;
static int shell;
static int handles[FILE_LIMIT]; /* menu: native handle + 1; shell: 1; 0 when free */
/* shell services work on paths and offsets, not on open handles */
static char file_path[FILE_LIMIT][PATH_LIMIT];
static int file_position[FILE_LIMIT];
static int file_length[FILE_LIMIT];
static char argument_text[ARGUMENT_TEXT];
static char *arguments[ARGUMENT_LIMIT];
static char screen_line[COLUMNS + 1];
static int column;
static int row;
static int printed;
int rt_saved_sp;

static void screen_newline(void)
{
    screen_line[column] = 0;
    host->text(4, row * 16 + 4, 0xFFFF, screen_line);
    host->present();
    column = 0;
    row++;
    if (row * 16 + 20 > host->height)
        row = 0;
}
static void console(char *s, int n)
{
    int i;
    if (shell)
    {
        host->console_write(s, n);
        return;
    }
    printed = 1;
    for (i = 0; i < n; i++)
    {
        if (s[i] == '\n')
            screen_newline();
        else
        {
            screen_line[column++] = s[i];
            if (column == COLUMNS)
                screen_newline();
        }
    }
}
/* the shell only accepts 8.3 names: "main.obj.td" becomes "main.td" */
static void short_name(char *path)
{
    int i;
    int leaf = 0;
    int first = -1;
    int last = -1;
    for (i = 0; path[i]; i++)
    {
        if (path[i] == '\\')
        {
            leaf = i + 1;
            first = -1;
            last = -1;
        }
        else if (path[i] == '.' && i > leaf)
        {
            if (first < 0)
                first = i;
            last = i;
        }
    }
    if (first == last)
        return;
    for (i = 0; path[last + i]; i++)
        path[first + i] = path[last + i];
    path[first + i] = 0;
}
/* the native form of a path: \\drv0\... */
static int native_path(char *path, char *out)
{
    char *image = host->image_path;
    int n = 0;
    int i;
    int last = -1;
    if (shell)
    {
        if (host->resolve_path(path, out))
            return -1;
        short_name(out);
        return 0;
    }
    if (path[0] == '\\' || path[0] == '/')
    {
        if (path[1] != '\\' && path[1] != '/')
            out[n++] = '\\';
    }
    else
    {
        for (i = 0; image[i]; i++)
            if (image[i] == '\\')
                last = i;
        if (last < 0 || last >= PATH_LIMIT - 1)
            return -1;
        for (i = 0; i <= last; i++)
            out[n++] = image[i];
    }
    for (i = 0; path[i]; i++)
    {
        if (n >= PATH_LIMIT - 1)
            return -1;
        out[n++] = path[i] == '/' ? '\\' : path[i];
    }
    out[n] = 0;
    return 0;
}
/* a bare file name next to the payload (the add-in folder) */
static int payload_folder_path(char *name, char *out)
{
    char *image = host->image_path;
    int n;
    int i;
    int last = -1;
    for (i = 0; name[i]; i++)
        if (name[i] == '\\' || name[i] == '/')
            return -1;
    for (i = 0; image[i]; i++)
        if (image[i] == '\\')
            last = i;
    if (last < 0 || last + i >= PATH_LIMIT)
        return -1;
    for (n = 0; n <= last; n++)
        out[n] = image[n];
    for (i = 0; name[i]; i++)
    {
        if (n >= PATH_LIMIT - 1)
            return -1;
        out[n++] = name[i];
    }
    out[n] = 0;
    return 0;
}
static int shell_open(int slot, char *path, int writing)
{
    char *native = file_path[slot];
    int size = 0;
    if (native_path(path, native))
        return -1;
    if (writing)
    {
        if (host->file_write(native, 0, native, 0, SHELL_CREATE_TRUNCATE) < 0)
            return -1;
    }
    else
    {
        size = host->file_size(native);
        if (size < 0)
        {
            if (payload_folder_path(path, native))
                return -1;
            size = host->file_size(native);
            if (size < 0)
                return -1;
        }
    }
    file_position[slot] = 0;
    file_length[slot] = size;
    handles[slot] = 1;
    return slot + 3;
}
int open(char *path, int flags, int mode)
{
    char native[PATH_LIMIT];
    int slot;
    int handle;
    for (slot = 0; slot < FILE_LIMIT && handles[slot]; slot++)
        ;
    if (slot == FILE_LIMIT)
        return -1;
    if (shell)
        return shell_open(slot, path, flags & 3);
    if (native_path(path, native))
        return -1;
    if (flags & 3)
    {
        /* replace the file: delete (may fail when absent), create, open for writing */
        host->os_call(0x35, (int)native, 0, 0, 0);
        if (host->os_call(0x34, (int)native, 1, 0, 0) < 0)
            return -1;
        handle = host->os_call(0x37, (int)native, 2, 0, 0);
    }
    else
        handle = host->os_call(0x37, (int)native, 1, 0, 0);
    if (handle < 0)
        return -1;
    handles[slot] = handle + 1;
    return slot + 3;
}
static int open_slot(int fd)
{
    if (fd < 3 || fd >= 3 + FILE_LIMIT || !handles[fd - 3])
        return -1;
    return fd - 3;
}
int read(int fd, char *buffer, int count)
{
    int slot = open_slot(fd);
    int left;
    if (slot < 0)
        return -1;
    if (!shell)
        return host->os_call(0x3C, handles[slot] - 1, (int)buffer, count, 0);
    left = file_length[slot] - file_position[slot];
    if (count > left)
        count = left;
    if (count <= 0)
        return 0;
    if (host->read_file(file_path[slot], file_position[slot], buffer, count) != count)
        return -1;
    file_position[slot] += count;
    return count;
}
int write(int fd, char *buffer, int count)
{
    int slot;
    if (fd == 1 || fd == 2)
    {
        console(buffer, count);
        return count;
    }
    slot = open_slot(fd);
    if (slot < 0)
        return -1;
    if (!shell)
        /* the native call may not return the byte count: any non-negative result is success */
        return host->os_call(0x3D, handles[slot] - 1, (int)buffer, count, 0) < 0 ? -1 : count;
    if (count && host->file_write(file_path[slot], file_position[slot], buffer, count, 0) != count)
        return -1;
    file_position[slot] += count;
    return count;
}
int close(int fd)
{
    int slot = open_slot(fd);
    int handle;
    if (slot < 0)
        return -1;
    handle = handles[slot] - 1;
    handles[slot] = 0;
    if (shell)
        return 0;
    return host->os_call(0x38, handle, 0, 0, 0) < 0 ? -1 : 0;
}

int unlink(char *path)
{
    char native[PATH_LIMIT];
    if (native_path(path, native))
        return -1;
    if (shell)
        return host->file_delete(native) < 0 ? -1 : 0;
    return host->os_call(0x35, (int)native, 0, 0, 0) < 0 ? -1 : 0;
}

int main(int argc, char **argv);
/* calls main; exit() unwinds to the same frame from any depth */
__asm__ static int rt_run(int argc, char **argv){
    "        mov.l   r8,@-r15"
    "        mov.l   r9,@-r15"
    "        mov.l   r10,@-r15"
    "        mov.l   r11,@-r15"
    "        mov.l   r12,@-r15"
    "        mov.l   r13,@-r15"
    "        mov.l   r14,@-r15"
    "        sts.l   pr,@-r15"
    "        mov.l   @(save,pc),r0"
    "        mov.l   r15,@r0"
    "        mov.l   @(entry,pc),r0"
    "        jsr     @r0"
    "        nop"
    "        lds.l   @r15+,pr"
    "        mov.l   @r15+,r14"
    "        mov.l   @r15+,r13"
    "        mov.l   @r15+,r12"
    "        mov.l   @r15+,r11"
    "        mov.l   @r15+,r10"
    "        mov.l   @r15+,r9"
    "        rts"
    "        mov.l   @r15+,r8"
    "        .align  4"
    "save:   .data.l _rt_saved_sp"
    "entry:  .data.l _main"} __asm__ void exit(int status){"        mov.l   @(save,pc),r0"
                                                           "        mov.l   @r0,r15"
                                                           "        mov     r4,r0"
                                                           "        lds.l   @r15+,pr"
                                                           "        mov.l   @r15+,r14"
                                                           "        mov.l   @r15+,r13"
                                                           "        mov.l   @r15+,r12"
                                                           "        mov.l   @r15+,r11"
                                                           "        mov.l   @r15+,r10"
                                                           "        mov.l   @r15+,r9"
                                                           "        rts"
                                                           "        mov.l   @r15+,r8"
                                                           "        .align  4"
                                                           "save:   .data.l _rt_saved_sp"}

/* "\\drv0\dir\sh4cc.edl" -> argv[0] "sh4cc", arguments from sh4cc.arg */
static int file_arguments(void)
{
    char name[PATH_LIMIT];
    char *image = host->image_path;
    int i;
    int start = 0;
    int dot;
    int n = 0;
    int fd;
    int used;
    int got;
    int argc;
    for (i = 0; image[i]; i++)
        if (image[i] == '\\' || image[i] == '/')
            start = i + 1;
    for (i = start; image[i] && n < PATH_LIMIT - 8; i++)
        name[n++] = image[i];
    dot = n;
    for (i = 0; i < n; i++)
        if (name[i] == '.')
            dot = i;
    name[dot] = 0;
    for (used = 0; name[used] && used < 31; used++)
        argument_text[used] = name[used];
    argument_text[used++] = 0;
    arguments[0] = argument_text;
    argc = 1;
    name[dot] = '.';
    name[dot + 1] = 'a';
    name[dot + 2] = 'r';
    name[dot + 3] = 'g';
    name[dot + 4] = 0;
    fd = open(name, 0, 0);
    if (fd < 0)
        return argc;
    start = used;
    while (used < ARGUMENT_TEXT - 1 &&
           (got = read(fd, argument_text + used, ARGUMENT_TEXT - 1 - used)) > 0)
        used += got;
    close(fd);
    argument_text[used] = 0;
    for (i = start; i < used; i++)
    {
        if (argument_text[i] == ' ' || argument_text[i] == '\n' || argument_text[i] == '\r' ||
            argument_text[i] == '\t')
            argument_text[i] = 0;
        else if ((i == start || !argument_text[i - 1]) && argc < ARGUMENT_LIMIT - 1)
            arguments[argc++] = argument_text + i;
    }
    return argc;
}
int edl_entry(struct edl_api *api)
{
    struct edl_event event;
    int argc;
    int status;
    int i;
    host = api;
    /* the loader reloads the image for every run, so statics start out initialized */
    shell = api->size >= 156 && api->shell_magic == 0x53484C31 && api->shell_version == 1;
    if (shell)
        status = rt_run(api->argc, api->argv);
    else
    {
        argc = file_arguments();
        arguments[argc] = 0;
        status = rt_run(argc, arguments);
    }
    for (i = 0; i < FILE_LIMIT; i++)
        if (handles[i])
            close(i + 3);
    if (!shell)
    {
        if (column)
            screen_newline();
        if (status)
            console("failed - press a key\n", 21);
        else
            console("done - press a key\n", 19);
        api->wait(&event);
    }
    if (shell)
        return status; /* Toybox prints a non-zero status */
    return status ? -1 : 0;
}
