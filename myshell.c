#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <errno.h>
#include <sys/select.h>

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
static volatile sig_atomic_t fg_pid = 0;


extern char **environ;

static int parse_line(char *line, char *argv[], bool *background);
static void execute(char *argv[], bool background, const char *cmdline);
static int add_job(pid_t pid, JobState state, const char *cmdline);
static void delete_job(pid_t pid);
static void list_jobs(void);
static Job *get_job_by_jid(int jid);
static void switch_job(int jid, bool background);
static Job *get_job_by_pid(pid_t pid);
static void wait_foreground(pid_t pid);
static void update_job_status(pid_t pid, int status);
static void signal_handler(int sig);
static void init_signals(void);
static void reap_jobs(void);
static void child_notice(int sig);
static void wait_input(void);

int main(void){
    
    char line[MAX_LINE];
    char cmdline[MAX_LINE];
    char *argv[MAX_LINE];

    setvbuf(stdin, NULL, _IONBF, 0);
    init_signals();

    while(1){
        printf("Myshell> ");
        fflush(stdout);

        wait_input();

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;

        reap_jobs();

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

        if (strcmp(argv[0], "fg") == 0 || 
            strcmp(argv[0], "bg") == 0){
            if (count != 2 || argv[1][0] != '%'){
                printf("Usage: %s %%jid\n", argv[0]);
                continue;
            }

            char *end;
            long jid = strtol(argv[1] + 1, &end, 10);

            if (*end != '\0' || jid < 1 || jid > MAX_JOBS){
                printf("Invalid job ID.\n");
                continue;
            }

            bool bg = strcmp(argv[0], "bg") == 0;

            switch_job((int)jid, bg);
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
        if (setpgid(0, 0) == -1){
            perror("setpgid");
            _exit(1);
        }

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
            wait_foreground(pid);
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

static Job *get_job_by_pid(pid_t pid){
    for (int i=0; i < MAX_JOBS; i++){
        if (jobs[i].state != UNDEF && jobs[i].pid == pid){
            return &jobs[i];
        }
    }

    return NULL;
}

static void switch_job(int jid, bool background){
    Job *job = get_job_by_jid(jid);

    if (job == NULL){
        printf("No such job.\n");
        return;
    }

    if (job->state == STOPPED){
        if (kill(job->pid, SIGCONT) == -1){
            perror("kill");
            return;
        }
    }

    job->state = background ? BG : FG;
    if (!background){
        wait_foreground(job->pid);
    }
}

static void wait_foreground(pid_t pid){
    int status;

    fg_pid = pid;

    for (;;){
        pid_t changed = waitpid(-1, &status,
                                WUNTRACED | WCONTINUED);

        if (changed < 0){
            if (errno == EINTR)
                continue;

            perror("waitpid");
            break;
        }

        update_job_status(changed, status);

        if (changed == pid && !WIFCONTINUED(status))
            break;
    }

    fg_pid = 0;
}

static void update_job_status(pid_t pid, int status){
    Job *job = get_job_by_pid(pid);

    if (job == NULL)
        return;

    if (WIFEXITED(status) || WIFSIGNALED(status)){
        delete_job(pid);
    }

    else if (WIFSTOPPED(status)){
        job->state = STOPPED;
    }

    else if (WIFCONTINUED(status)){
        if (job->state == STOPPED){
            job->state = BG;
        }
    }
}

static void init_signals(void){
    struct sigaction sa = {0};
    struct sigaction ch = {0};

    ch.sa_flags = SA_RESTART;
    ch.sa_handler = child_notice;
    sigemptyset(&ch.sa_mask);

    if (sigaction(SIGCHLD, &ch, NULL) == -1){
        perror("sigaction");
        exit(1);
    }

    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;

    if (sigaction(SIGINT, &sa, NULL) == -1 ||
        sigaction(SIGTSTP, &sa, NULL) == -1){
        perror("sigaction");
        exit(1);
    }
}

static void signal_handler(int sig){
    int saved_errno = errno;
    pid_t pid = fg_pid;

    if (pid > 0){
        kill(-pid, sig);
    }

    errno = saved_errno;
}

static void reap_jobs(void){
    int status;
    pid_t pid;

    while ((pid = waitpid(-1, &status,
           WNOHANG | WUNTRACED | WCONTINUED)) > 0){
        update_job_status(pid, status);
    }
}

static void child_notice(int sig){
    (void)sig;
}

static void wait_input(void){
    sigset_t block, old;

    sigemptyset(&block);
    sigaddset(&block, SIGCHLD);

    // 暂时屏蔽 SIGCHLD
    if (sigprocmask(SIG_BLOCK, &block, &old) == -1){
        perror("sigprocmask");
        exit(1);
    }

    for (;;){
        reap_jobs();

        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);

        // 等待输入，同时临时恢复原来的信号屏蔽设置
        int n = pselect(STDIN_FILENO + 1, &fds,
                        NULL, NULL, NULL, &old);

        if (n > 0)
            break;

        if (n < 0 && errno != EINTR){
            perror("pselect");
            exit(1);
        }
    }

    // 恢复原有的信号屏蔽设置
    if (sigprocmask(SIG_SETMASK, &old, NULL) == -1){
        perror("sigprocmask");
        exit(1);
    }
}
