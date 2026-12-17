#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

extern char **environ;

int main(void){
    char line[32];

    while(1){
        printf("Myshell> ");
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;
        
        char *argv[32];
        int argc = 0;

        char *token = strtok(line, " \t\n");

        while(token != NULL){
            argv[argc] = token;
            argc++;

            token = strtok(NULL, " \t\n");
        }
        argv[argc] = NULL;
        
        if (argc == 0)
            continue;

        if (strcmp(argv[0], "exit") == 0){
            break;
        }

        pid_t pid = fork();

        if (pid<0){
            perror("fork");
        }

        else if (pid == 0){
            execve(argv[0], argv, environ);

            perror("execve");
            _exit(1);
        }

        else {
            waitpid(pid, NULL, 0);
        }
    }
}