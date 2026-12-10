// secpol_probe: one open() or path registration as its own security type; prints the outcome.

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <secpol/secpol.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/stat.h>
#include <unistd.h>

// Exit codes, for a caller that checks them; the host script reads the printed line instead.
// Setup failure is its own code so it is never taken for a refusal.
#define EXIT_ALLOWED 0
#define EXIT_REFUSED 1
#define EXIT_USAGE   2
#define EXIT_SETUP   3

static int usage(void)
{
    fprintf(stderr, "usage: secpol_probe open|attach <path>\n");
    return EXIT_USAGE;
}

// Takes an error number, returns its symbol for the errors a refusal can give, else "other".
static const char *errno_name(int e)
{
    switch (e) {
    case EPERM:  return "EPERM";
    case EACCES: return "EACCES";
    case ENOENT: return "ENOENT";
    case EBUSY:  return "EBUSY";
    case ENOSYS: return "ENOSYS";
    case EINVAL: return "EINVAL";
    default:     return "other";
    }
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return usage();
    const char *op = argv[1], *path = argv[2];
    // The type on -T gave this process, looked up in the policy file; a NULL handle fails the
    // lookup, so the file is opened. No name when no policy is loaded.
    secpol_file_t *pol = secpol_open(NULL, 0);
    const char *type = pol ? secpol_get_type_name(pol, secpol_type_id()) : NULL;
    if (!type)
        type = "(no policy)";

    int e;
    if (strcmp(op, "open") == 0) {
        // O_RDWR, as every ClearSweep client opens these paths
        int fd = open(path, O_RDWR);
        e = fd == -1 ? errno : 0;
        if (fd != -1)
            close(fd);
    } else if (strcmp(op, "attach") == 0) {
        // Register the path as a resource manager would; the policy's allow_attach rules decide.
        dispatch_t *dpp = dispatch_create();
        if (!dpp) {
            fprintf(stderr, "secpol_probe: dispatch_create: %s\n", strerror(errno));
            return EXIT_SETUP;
        }
        static resmgr_connect_funcs_t connect_funcs;
        static resmgr_io_funcs_t io_funcs;
        static iofunc_attr_t attr;
        iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
        iofunc_attr_init(&attr, S_IFCHR | 0600, NULL, NULL);
        int id = resmgr_attach(dpp, NULL, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);
        e = id == -1 ? errno : 0;
        if (id != -1)
            resmgr_detach(dpp, id, 0);
    } else {
        return usage();
    }

    if (e == 0) {
        printf("secpol_probe: %s %s as %s: allowed\n", op, path, type);
        return EXIT_ALLOWED;
    }
    printf("secpol_probe: %s %s as %s: refused, %s (%s)\n", op, path, type, errno_name(e),
           strerror(e));
    return EXIT_REFUSED;
}
