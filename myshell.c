#include <stdio.h>
#include <string.h>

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

        printf("argc = %d\n", argc);

        for(int i = 0; i < argc; i++){
        printf("argv[%d] = %s\n", i, argv[i]);
}
    }
}