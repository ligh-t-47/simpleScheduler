// Necessary header files.
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>


typedef struct SchedulerCommand {
    int type;
    char path[PATH_MAX];
} SchedulerCommand;


// Store the information of one submitted job.
typedef struct Job {
    char name[PATH_MAX];
    pid_t pid;
    long long run_no;
    long long wait_no;
    int finished;
    struct Job *next_job;
    struct Job *next_waiting;
} Job;


// Keep a list of all jobs and a separate FIFO ready queue.
Job *first_job = NULL;
Job *last_job = NULL;
Job *queue_start = NULL;
Job *queue_end = NULL;
Job **current_jobs = NULL;
int current_no = 0;
int ncpu = 1;
int command_fd = -1;
int exit_requested = 0;
long long tslice = 100;


// A function to read a complete command from the pipe.
int read_pipe(int fd, void *buffer, size_t size) {
    char *p = buffer;
    size_t done = 0;

    while (done < size) {
        ssize_t n = read(fd, p + done, size - done);

        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            return done == 0 ? 0 : -1;
        }

        done += (size_t)n;
    }

    return 1;
}


// A function to add a job to the rear of the ready queue.
void add_job_to_queue(Job *job) {
    job->next_waiting = NULL;

    if (queue_end == NULL) {
        queue_start = job;
    }
    else {
        queue_end->next_waiting = job;
    }

    queue_end = job;
}


// A function to remove the first job from the ready queue.
Job *get_job_from_queue(void) {
    Job *job = queue_start;

    if (job != NULL) {
        queue_start = job->next_waiting;

        if (queue_start == NULL) {
            queue_end = NULL;
        }

        job->next_waiting = NULL;
    }

    return job;
}


// A function to find a job using its process ID.
Job *find_job_pid(pid_t pid) {
    for (Job *job = first_job; job != NULL; job = job->next_job) {
        if (job->pid == pid) {
            return job;
        }
    }

    return NULL;
}


// A function to check which submitted jobs have finished.
void check_finished(void) {
    pid_t pid;

    while ((pid = waitpid(-1, NULL, WNOHANG)) > 0) {
        Job *job = find_job_pid(pid);

        if (job != NULL) {
            job->finished = 1;
        }
    }

    if (pid < 0 && errno != ECHILD && errno != EINTR) {
        perror("waitpid");
    }
}


// A function to create a process for a submitted executable.
void create_job(const char *path) {
    if (strlen(path) >= sizeof(((Job *)0)->name)) {
        write(2, "Error: Executable path is too long\n", sizeof("Error: Executable path is too long\n") - 1);
        return;
    }

    // Reserve space for the job information.
    Job *job = calloc(1, sizeof(Job));
    if (job == NULL) {
        perror("calloc job");
        return;
    }

    strcpy(job->name, path);

    // Create the process for this submitted job.
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork job");
        free(job);
        return;
    }

    // Code executed by the submitted process.
    if (pid == 0) {
        char *args[2];

        close(command_fd);
        signal(SIGINT, SIG_IGN);
        signal(SIGPIPE, SIG_IGN);

        args[0] = (char *)path;
        args[1] = NULL;
        execvp(path, args);

        // This runs only if execvp fails.
        perror("execvp job");
        _exit(127);
    }

    // Wait until dummy_main.h stops the job at its startup gate.
    int status;
    pid_t result;

    do {
        result = waitpid(pid, &status, WUNTRACED);
    } while (result < 0 && errno == EINTR);

    // Only add the job if it has stopped successfully.
    if (result != pid || !WIFSTOPPED(status)) {
        write(2, "Error: Job did not reach the startup gate\n", sizeof("Error: Job did not reach the startup gate\n") - 1);

        if (result < 0) {
            kill(pid, SIGKILL);
            while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
            }
        }

        free(job);
        return;
    }

    // Add the job to the full job list.
    job->pid = pid;

    if (last_job == NULL) {
        first_job = job;
    } else {
        last_job->next_job = job;
    }

    last_job = job;

    // New jobs enter the rear of the ready queue.
    add_job_to_queue(job);
}


// A function to read one command sent by SimpleShell.
void read_command(void) {
    SchedulerCommand command;
    int result = read_pipe(command_fd, &command, sizeof(command));

    if (result == 1) {
        // Type 1 means submit a job; type 2 means shut down.
        if (command.type == 1) {
            if (command.path[0] != '\0') {
                create_job(command.path);
            }
        } else if (command.type == 2) {
            exit_requested = 1;
        }

        return;
    }

    // A closed or broken pipe means no more commands can arrive.
    if (result < 0) {
        perror("read command");
    }

    exit_requested = 1;
    close(command_fd);
    command_fd = -1;
}


// A function to process commands already waiting in the pipe.
void read_commands(void) {
    struct pollfd fd;

    while (command_fd >= 0) {
        fd.fd = command_fd;
        fd.events = POLLIN;
        fd.revents = 0;

        // Do not wait here; only check whether a command is ready.
        if (poll(&fd, 1, 0) <= 0) {
            break;
        }
        if (!(fd.revents & (POLLIN | POLLHUP | POLLERR))) {
            break;
        }

        read_command();
    }
}


// A function to check whether every submitted job has finished.
int all_done(void) {
    for (Job *job = first_job; job != NULL; job = job->next_job) {
        if (!job->finished) {
            return 0;
        }
    }

    return 1;
}


// A function to start jobs from the front of the ready queue.
void start_processes(void) {
    current_no = 0;

    // Start at most NCPU jobs in this time slice.
    while (current_no < ncpu) {
        Job *job = get_job_from_queue();

        if (job == NULL) {
            break;
        }
        if (job->finished) {
            continue;
        }

        // Jobs are stopped at startup or at the end of the last time slice.
        if (kill(job->pid, SIGCONT) < 0) {
            check_finished();

            if (!job->finished) {
                job->finished = 1;
            }

            continue;
        }

        job->run_no++;
        current_jobs[current_no++] = job;
    }
}


// A function to wait for one time slice.
void wait_slice(void) {
    struct timespec remaining;

    remaining.tv_sec = (time_t)(tslice / 1000);
    remaining.tv_nsec = (long)(tslice % 1000) * 1000000L;

    while (nanosleep(&remaining, &remaining) < 0) {
        if (errno == EINTR) {
            continue;
        }

        perror("nanosleep");
        break;
    }
}


// A function to stop a running job and check whether it has finished.
void stop_process(Job *job) {
    int status;

    if (job->finished) {
        return;
    }

    // Stop the job at the end of its time slice.
    if (kill(job->pid, SIGSTOP) < 0 && errno != ESRCH) {
        perror("kill SIGSTOP");
    }

    // Wait until the job stops or exits.
    pid_t result;
    do {
        result = waitpid(job->pid, &status, WUNTRACED);
    }
    while (result < 0 && errno == EINTR);

    if (result == job->pid) {
        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            job->finished = 1;
        }
    }
    else if (result < 0) {
        if (errno != ECHILD) {
            perror("waitpid stop");
        }
        job->finished = 1;
    }
}


// A function to finish a time slice and prepare the next ready queue.
void finish_quantum(void) {
    check_finished();

    // Stop every job that was running in this time slice.
    for (int i = 0; i < current_no; i++) {
        stop_process(current_jobs[i]);
    }

    // Count one waiting time slice for jobs already in the ready queue.
    for (Job *job = queue_start; job != NULL; job = job->next_waiting) {
        if (!job->finished) {
            job->wait_no++;
        }
    }

    // Read new submissions before putting the jobs that just ran back in line.
    read_commands();
    check_finished();

    // Put unfinished jobs at the rear of the ready queue.
    for (int i = 0; i < current_no; i++) {
        Job *job = current_jobs[i];

        if (!job->finished) {
            add_job_to_queue(job);
        }

        current_jobs[i] = NULL;
    }

    current_no = 0;
}


// A function to print the details of all submitted jobs.
void send_details(void) {
    for (Job *job = first_job; job != NULL; job = job->next_job) {
        long long completion = job->run_no + job->wait_no;

        // A job must have a minimum completion time of one time slice.
        if (completion < 1) {
            completion = 1;
        }

        printf("\nJob: %s\nPID: %ld\nCompletion Time: %lld x TSLICE (%lld ms)\nWait Time: %lld x TSLICE (%lld ms)\n", job->name, (long)job->pid, completion, completion * tslice, job->wait_no, job->wait_no * tslice);
    }

    fflush(stdout);
}


// The main function of SimpleScheduler.
int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "Usage: ./scheduler command_fd NCPU TSLICE\n");
        return 1;
    }

    // Read the pipe descriptor, NCPU and TSLICE from the arguments.
    char *end_fd, *end_ncpu, *end_tslice;
    errno = 0;

    long command_pipe_fd = strtol(argv[1], &end_fd, 10);
    long cpu_count = strtol(argv[2], &end_ncpu, 10);
    long long tslice_ms = strtoll(argv[3], &end_tslice, 10);

    // Check that all three arguments contain valid positive values.
    if (errno != 0 || *end_fd != '\0' || *end_ncpu != '\0' || *end_tslice != '\0' || command_pipe_fd < 0 || cpu_count <= 0 || cpu_count > INT_MAX || tslice_ms <= 0) {
        fprintf(stderr, "Error: Invalid scheduler arguments\n");
        return 1;
    }

    command_fd = (int)command_pipe_fd;
    ncpu = (int)cpu_count;
    tslice = tslice_ms;

    // The scheduler should not stop when the user presses Ctrl+C in the shell.
    signal(SIGINT, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);

    // Reserve space for the jobs running in the current time slice.
    current_jobs = calloc((size_t)ncpu, sizeof(Job *));
    if (current_jobs == NULL) {
        perror("calloc current jobs");
        close(command_fd);
        return 1;
    }

    // Keep scheduling jobs until shutdown is requested and all jobs finish.
    while (1) {
        check_finished();
        read_commands();

        if (exit_requested && all_done()) {
            break;
        }

        if (queue_start != NULL) {
            start_processes();

            if (current_no > 0) {
                wait_slice();
                finish_quantum();
            }

            continue;
        }

        // If no job is ready, wait for the next command from SimpleShell.
        if (command_fd >= 0) {
            read_command();
        } else {
            exit_requested = 1;
        }
    }

    // Print the final information before freeing the job records.
    send_details();

    while (first_job != NULL) {
        Job *next = first_job->next_job;
        free(first_job);
        first_job = next;
    }

    free(current_jobs);

    if (command_fd >= 0) {
        close(command_fd);
    }

    return 0;
}

