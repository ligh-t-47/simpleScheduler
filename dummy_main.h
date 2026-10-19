#include <signal.h>
#include <stdio.h>

int dummy_main(int argc, char **argv);

int main(int argc, char **argv) {
    // Stop the program until SimpleScheduler starts it.
    if (raise(SIGSTOP) != 0) {
        perror("raise SIGSTOP");
        return 1;
    }

    // Run the original main function after the process is resumed.
    int ret = dummy_main(argc, argv);
    return ret;
}

#define main dummy_main

