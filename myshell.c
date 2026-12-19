#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/wait.h>

extern char **environ;

static int parse_line(char *line, char *argv[], bool *background);
static void execute(char *argv[], bool background);

int main(void){
    
    char line[32];
    char *argv[32];

    while(1){
        while (waitpid(-1, NULL, WNOHANG) > 0){
        }

        printf("Myshell> ");
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;

        bool background = false;
        int count = parse_line(line, argv, &background);

        if (count == 0)
            continue;

        if (strcmp(argv[0], "exit") == 0){
            break;
        }

        execute(argv, background);
    }

    return 0;
}


static int parse_line(char *line, char *argv[], bool *background){
    int argc = 0;
    char *token = strtok(line, " \t\n");

    while(token != NULL){
        argv[argc] = token;
        argc++;

        token = strtok(NULL, " \t\n");
    }
    
    if (argc > 0 && strcmp(argv[argc-1], "&") == 0){
        *background = true;
        argc--;
    }

    argv[argc] = NULL;

    return argc;
}

static void execute(char *argv[], bool background){
    pid_t pid = fork();

    if (pid<0){
        perror("fork");
    }

    else if (pid == 0){
        execve(argv[0], argv, environ);

        perror("execve");
        _exit(1);
    }

    else if (background){
        printf("[bg] PID = %ld\n", (long)pid);
    }

    else {
        waitpid(pid, NULL, 0);
    }

}
