#include <stdio.h>

int main(void){
    char line[32];

    while(1){
        printf("Myshell> ");
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;
        
        if (line[0] == '\n')
            continue;
        
        printf("Received: %s", line);
    }
}