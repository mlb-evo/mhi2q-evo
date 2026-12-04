/* Model the actual dmdt symptom: newline output followed by _Exit, no fflush. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    const char *mode = getenv("CAPTURE_CASE");
    const char *pid_file = getenv("CAPTURE_PID_FILE");
    int i;
    if (pid_file) {
        FILE *f = fopen(pid_file, "w");
        if (!f)
            return 99;
        fprintf(f, "%ld\n", (long)getpid());
        fclose(f);
    }
    if (argc != 2 || (strcmp(argv[1], "gd") && strcmp(argv[1], "gs")))
        return 98;
    if (mode && !strcmp(mode, "empty"))
        _Exit(0);
    if (mode && !strcmp(mode, "failure")) {
        fprintf(stderr, "fake IPC failure\n");
        _Exit(7);
    }
    if (mode && !strcmp(mode, "hang")) {
        for (;;)
            pause();
    }
    if (mode && !strcmp(mode, "large")) {
        for (i = 0; i < 4000; ++i)
            printf("displayable row %04d\n", i);
        _Exit(0);
    }
    if (!strcmp(argv[1], "gd"))
        printf("displaymanager knows 2 displayables:\n 33 Software 1440 x 455\n 98 Software 328 x "
               "181\n");
    else
        printf("displaymanager reports the following system information:\n context id: 74\n");
    _Exit(0);
}
