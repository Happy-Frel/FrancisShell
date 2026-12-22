#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

#define MAX_JOBS 16
#define MAX_LINE 128

typedef enum {
    UNDEF,
    FG,
    BG,
    STOPPED
} JobState;

typedef struct 
{
    int jid;
    pid_t pid;
    JobState state;
    char cmdline[MAX_LINE];
} Job;

static Job jobs[MAX_JOBS];


extern char **environ;

static int parse_line(char *line, char *argv[], bool *background);
static void execute(char *argv[], bool background, const char *cmdline);
static int add_job(pid_t pid, JobState state, const char *cmdline);
static void delete_job(pid_t pid);
static void list_jobs();
static Job *get_job_by_jid(int jid);
static void foreground_job(int jid);

int main(void){
    
    char line[MAX_LINE];
    char cmdline[MAX_LINE];
    char *argv[MAX_LINE];

    while(1){
        pid_t pid;
        while ((pid = waitpid(-1, NULL, WNOHANG)) > 0){
            delete_job(pid);
        }

        printf("Myshell> ");
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;

        line[strcspn(line, "\n")] = '\0';
        strcpy(cmdline, line);

        bool background = false;
        int count = parse_line(line, argv, &background);

        if (count == 0)
            continue;

        if (strcmp(argv[0], "exit") == 0){
            break;
        }

        if (strcmp(argv[0], "jobs") == 0){
            list_jobs();
            continue;
        }

        if (strcmp(argv[0], "fg") == 0){
            if (count != 2 || argv[1][0] != '%'){
                printf("Usage: fg %%jid\n");
                continue;
            }

            char *end;
            long jid = strtol(argv[1] + 1, &end, 10);

            if (*end != '\0' || jid < 1 || jid > MAX_JOBS){
                printf("Invalid job ID.\n");
                continue;
            }

            foreground_job((int)jid);
            continue;
        }

        execute(argv, background, cmdline);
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

static void execute(char *argv[], bool background, const char *cmdline){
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
        JobState state = background ? BG : FG;

        int jid = add_job(pid, state, cmdline);

        if (background){
            printf("[%d] PID = %ld\n", jid, (long)pid);
        }

        else {
            if (waitpid(pid, NULL, 0) == pid){
                delete_job(pid);
            }
        }
    }
}

static int add_job(pid_t pid, JobState state, const char *cmdline){
    for (int i=0; i < MAX_JOBS; i++){
        if (jobs[i].state == UNDEF){
            jobs[i].jid = i+1;
            jobs[i].pid = pid;
            jobs[i].state = state;
            strcpy(jobs[i].cmdline, cmdline);

            return jobs[i].jid;
        }
    }

    return -1;
}

static void delete_job(pid_t pid){
    for (int i=0; i < MAX_JOBS; i++){
        if (jobs[i].state != UNDEF && jobs[i].pid == pid){
            jobs[i] = (Job){0};
            return;
        }
    }
}

static void list_jobs(void) {
    for (int i=0; i < MAX_JOBS; i++){
        if (jobs[i].state == UNDEF)
            continue;
        
        printf("[%d] (%ld) ", jobs[i].jid, (long)jobs[i].pid);

        switch (jobs[i].state){
            case FG:
                printf("Foreground ");
                break;

            case BG:
                printf("Running ");
                break;

            case STOPPED:
                printf("Stopped ");
                break;

            default:
                break;
        }

        printf("%s\n", jobs[i].cmdline);
    }
}

static Job *get_job_by_jid(int jid){
    if (jid < 1 || jid > MAX_JOBS)
        return NULL;
    
    if (jobs[jid-1].state == UNDEF)
        return NULL;

    return &jobs[jid - 1];
}

static void foreground_job(int jid){
    Job *job = get_job_by_jid(jid);

    if (job == NULL){
        printf("No such job.\n");
        return;
    }

    job->state = FG;
    
    pid_t pid = job->pid;

    if (waitpid(pid, NULL, 0) == pid){
        delete_job(pid);
    }
}
