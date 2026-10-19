all: shell scheduler 

shell: simple-shell.c
	gcc simple-shell.c -o shell

scheduler: simple-scheduler.c
	gcc simple-scheduler.c -o scheduler

clean:
	rm -f shell scheduler
