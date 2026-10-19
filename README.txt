SimpleScheduler - Group 43

How to compile and run:
1. Open a terminal in this folder on Linux or WSL.
2. Type `make` to compile SimpleShell, SimpleScheduler and the example jobs.
3. Start the shell using `./shell NCPU TSLICE`, where TSLICE is in milliseconds.
   For example: `./shell 2 100`
4. Submit an executable using `submit ./helloworld` or `submit ./fib`.
5. Type `exit` or press Ctrl+C to stop accepting new jobs.
6. SimpleScheduler lets submitted jobs finish naturally and prints each job's
   name, PID, completion time and wait time to the terminal.
7. Type `make clean` to remove the generated executables.

Important points:
1. Submitted jobs must include `dummy_main.h` immediately after `stdio.h`.
2. Submitted jobs cannot use blocking calls such as scanf or sleep.
3. Submitted jobs cannot take command-line arguments.
4. Pipes are not supported in submitted commands by SimpleScheduler.
5. Use a private GitHub repository for version control, as required by the assignment.

Files:
- simple-shell.c: reads user commands, creates the command pipe and starts the
  separate scheduler executable using fork() and execvp().
- simple-scheduler.c: reads submit/shutdown commands, creates jobs, manages the
  ready queue, performs round-robin scheduling and prints final job reports.
- dummy_main.h: stops a submitted program before its actual main runs; the
  scheduler resumes it when its time slice begins.
- fib.c and helloworld.c: example submitted programs.
- job.c: an additional test program.
- designDocument.txt: explanation of the implementation.

SimpleShell and SimpleScheduler use one pipe for command messages. Final job
reports are printed by the scheduler to the same standard output inherited from
the shell; no report pipe is used.
