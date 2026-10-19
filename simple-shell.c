// Necessary header files.
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>


typedef struct SchedulerCommand {
    int type;
    char path[PATH_MAX];
} SchedulerCommand;


char input[1000];
volatile sig_atomic_t shell = 1;


// A function to handle Ctrl+C.
void my_handler(int signum) {
    if (signum == SIGINT) {
        shell = 0;
    }
}


// A function to display the prompt and read one command.
char *read_user_input(void) {
    int used = 0;
    int too_long = 0;
    char ch;

    write(1, "simple-shell$ ", 14);

    while (1) {
        ssize_t n = read(0, &ch, 1);

        if (n < 0) {
            if (errno == EINTR && shell) {
                continue;
            }
            return NULL;
        }

        if (n == 0) {
            if (used == 0 && !too_long) {
                return NULL;
            }
            break;
        }

        if (ch == '\n') {
            break;
        }

        if (used < (int)sizeof(input) - 1) {
            input[used++] = ch;
        }
        else {
            too_long = 1;
        }
    }

    if (too_long) {
        write(2, "Error: command is too long\n", sizeof("Error: command is too long\n") - 1);
        input[0] = '\0';
        return input;
    }

    input[used] = '\0';
    return input;
}


// A function to write a complete command to the pipe.
int write_pipe(int fd, const void *buffer, size_t size) {
    const char *p = buffer;
    size_t done = 0;

    while (done < size) {
        ssize_t n = write(fd, p + done, size - done);

        if (n < 0 && errno == EINTR) {
            continue;
        }

        if (n <= 0) {
            return 0;
        }

        done += (size_t)n;
    }

    return 1;
}


// A function to start SimpleScheduler using execvp.
pid_t start_scheduler(int ncpu, long long tslice_ms, int *command_fd) {
    int command_pipe[2];

    if (pipe(command_pipe) < 0) {
        perror("pipe");
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork scheduler");
        close(command_pipe[0]);
        close(command_pipe[1]);
        return -1;
    }

    // Code executed by the scheduler process.
    if (pid == 0) {
        char command_arg[20], ncpu_arg[20], tslice_arg[32];

        close(command_pipe[1]);
        signal(SIGINT, SIG_IGN);
        signal(SIGPIPE, SIG_IGN);

        snprintf(command_arg, sizeof(command_arg), "%d", command_pipe[0]);
        snprintf(ncpu_arg, sizeof(ncpu_arg), "%d", ncpu);
        snprintf(tslice_arg, sizeof(tslice_arg), "%lld", tslice_ms);

        // Start the separate scheduler executable.
        char *args[] = {"./scheduler", command_arg, ncpu_arg, tslice_arg, NULL};
        execvp(args[0], args);
        perror("execvp scheduler");
        _exit(127);
    }

    close(command_pipe[0]);
    *command_fd = command_pipe[1];
    return pid;
}


// A function to check the command and send it to SimpleScheduler.
int launch(char *command, int command_fd) {
    char *args[3];
    int argc = 0;
    char *token;

    if (strchr(command, '|') != NULL) {
        write(1, "Error: Pipes are not allowed in SimpleScheduler\n", sizeof("Error: Pipes are not allowed in SimpleScheduler\n") - 1);
        return 1;
    }

    token = strtok(command, " \t");
    while (token != NULL) {
        if (argc == 2) {
            write(1, "Usage: submit ./executable (or exit)\n", sizeof("Usage: submit ./executable (or exit)\n") - 1);
            return 1;
        }

        args[argc++] = token;
        token = strtok(NULL, " \t");
    }
    args[argc] = NULL;

    if (argc == 0) {
        return 1;
    }

    if (strcmp(args[0], "exit") == 0 || strcmp(args[0], "quit") == 0) {
        if (argc == 1) {
            return 0;
        }

        write(1, "Usage: exit\n", sizeof("Usage: exit\n") - 1);
        return 1;
    }

    if (strcmp(args[0], "submit") != 0 || argc != 2) {
        write(1, "Usage: submit ./executable (or exit)\n", sizeof("Usage: submit ./executable (or exit)\n") - 1);
        return 1;
    }

    SchedulerCommand msg = {0};
    if (strlen(args[1]) >= sizeof(msg.path)) {
        write(1, "Error: Executable path is too long\n", sizeof("Error: Executable path is too long\n") - 1);
        return 1;
    }

    msg.type = 1;
    strcpy(msg.path, args[1]);

    if (!write_pipe(command_fd, &msg, sizeof(msg))) {
        perror("write submission");
    }
    else {
        char message[1200];
        int n = snprintf(message, sizeof(message), "Submitted job: %s\n", args[1]);

        if (n > 0) {
            write_pipe(1, message, (size_t)n);
        }
    }

    return 1;
}


// The main loop of SimpleShell.
void shell_loop(int command_fd) {
    while (shell) {
        char *command = read_user_input();

        if (command == NULL) {
            break;
        }

        if (command[0] == '\0') {
            continue;
        }

        if (!shell || launch(command, command_fd) == 0) {
            break;
        }
    }
}


// The main function of SimpleShell.
int main(int argc, char **argv) {
    if (argc != 3) {
        write(2, "Usage: ./shell NCPU TSLICE_ms\n", sizeof("Usage: ./shell NCPU TSLICE_ms\n") - 1);
        return 1;
    }

    char *end_ncpu, *end_tslice;
    errno = 0;
    long ncpu = strtol(argv[1], &end_ncpu, 10);
    long tslice = strtol(argv[2], &end_tslice, 10);

    if (errno != 0 || end_ncpu == argv[1] || *end_ncpu != '\0' ||
        end_tslice == argv[2] || *end_tslice != '\0' ||
        ncpu <= 0 || ncpu > INT_MAX || tslice <= 0) {
        write(2, "Error: NCPU and TSLICE must be positive integers\n", sizeof("Error: NCPU and TSLICE must be positive integers\n") - 1);
        return 1;
    }

    struct sigaction sig = {0};
    sig.sa_handler = my_handler;
    sigemptyset(&sig.sa_mask);

    if (sigaction(SIGINT, &sig, NULL) < 0) {
        perror("sigaction");
        return 1;
    }

    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("signal SIGPIPE");
        return 1;
    }

    int command_fd = -1;
    pid_t scheduler_pid = start_scheduler((int)ncpu, tslice, &command_fd);
    if (scheduler_pid < 0) {
        return 1;
    }

    shell_loop(command_fd);

    SchedulerCommand msg = {0};
    msg.type = 2;

    if (!write_pipe(command_fd, &msg, sizeof(msg))) {
        perror("write shutdown");
    }
    close(command_fd);

    write(1, "\nSimpleShell terminating. Waiting for submitted jobs to finish...\n", sizeof("\nSimpleShell terminating. Waiting for submitted jobs to finish...\n") - 1);

    // The scheduler prints the final job details to the same stdout.
    if (waitpid(scheduler_pid, NULL, 0) < 0 && errno != EINTR) {
        perror("waitpid scheduler");
    }

    write(1, "SimpleShell exited.\n", sizeof("SimpleShell exited.\n") - 1);
    return 0;
}

