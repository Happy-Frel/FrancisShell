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

// 每个任务对应一个子进程。UNDEF 为零，静态初始化后所有表项均为空闲。
static Job jobs[MAX_JOBS];
// 信号处理函数通过该变量找到前台进程组，0 表示当前没有前台任务。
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

// 循环读取命令，直接处理内建命令，其余命令交给 execute()。
int main(void){
    
    char line[MAX_LINE];
    char cmdline[MAX_LINE];
    char *argv[MAX_LINE];

    // 禁用标准库的预读，避免下一行已在 stdin 缓冲区中，pselect 却仍在等待。
    setvbuf(stdin, NULL, _IONBF, 0);
    init_signals();

    while(1){
        printf("Myshell> ");
        fflush(stdout);

        wait_input();

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;

        // 处理读入命令期间发生的状态变化，让 jobs、fg 和 bg 使用最新记录。
        reap_jobs();

        // strtok 会改写 line，先保存一份去掉换行符的完整命令。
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

            // 跳过 %，用 end 检查编号后是否还有未转换的字符。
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


// 原地拆分命令并返回参数个数。argv 中的指针指向 line 内部。
static int parse_line(char *line, char *argv[], bool *background){
    int argc = 0;
    char *token = strtok(line, " \t\n");

    while(token != NULL){
        argv[argc] = token;
        argc++;

        token = strtok(NULL, " \t\n");
    }
    
    // 末尾独立的 & 只决定运行方式，不传给外部程序。
    if (argc > 0 && strcmp(argv[argc-1], "&") == 0){
        *background = true;
        argc--;
    }

    // execve 通过空指针判断参数列表的末尾。
    argv[argc] = NULL;

    return argc;
}

// 执行外部命令。argv 用于加载程序，cmdline 保留完整命令供 jobs 显示。
static void execute(char *argv[], bool background, const char *cmdline){
    pid_t pid = fork();

    if (pid<0){
        perror("fork");
    }

    else if (pid == 0){
        // 让子进程单独成组，Shell 就能只向前台任务所在的进程组转发信号。
        if (setpgid(0, 0) == -1){
            perror("setpgid");
            _exit(1);
        }

        execve(argv[0], argv, environ);

        // 只有加载失败才会执行到这里。退出子进程，避免它也回到 Shell 主循环。
        perror("execve");
        _exit(1);
    }

    else {
        // 父进程统一登记前后台任务，只有前台任务需要在这里等待。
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

// 在首个空闲位置登记任务，返回从 1 开始的 JID。表满时返回 -1。
static int add_job(pid_t pid, JobState state, const char *cmdline){
    for (int i=0; i < MAX_JOBS; i++){
        if (jobs[i].state == UNDEF){
            jobs[i].jid = i+1;
            jobs[i].pid = pid;
            jobs[i].state = state;
            // 每个任务单独保存命令，避免下一次输入覆盖原有记录。
            strcpy(jobs[i].cmdline, cmdline);

            return jobs[i].jid;
        }
    }

    return -1;
}

// 子进程被回收后清空对应表项，释放该 JID 供后续任务复用。
static void delete_job(pid_t pid){
    for (int i=0; i < MAX_JOBS; i++){
        if (jobs[i].state != UNDEF && jobs[i].pid == pid){
            jobs[i] = (Job){0};
            return;
        }
    }
}

// 按 JID 顺序列出仍在运行或已暂停的任务。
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

// JID 等于数组下标加一，可以直接定位表项。编号无效或已释放时返回 NULL。
static Job *get_job_by_jid(int jid){
    if (jid < 1 || jid > MAX_JOBS)
        return NULL;
    
    if (jobs[jid-1].state == UNDEF)
        return NULL;

    return &jobs[jid - 1];
}

// PID 由操作系统分配，需遍历作业表找到 waitpid 返回的子进程。
static Job *get_job_by_pid(pid_t pid){
    for (int i=0; i < MAX_JOBS; i++){
        if (jobs[i].state != UNDEF && jobs[i].pid == pid){
            return &jobs[i];
        }
    }

    return NULL;
}

// fg 和 bg 共用切换逻辑。恢复暂停的任务后，只有 fg 需要等待。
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

// 等待指定的前台任务暂停或终止，同时处理其他子进程的状态变化。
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

        // 前台任务刚恢复运行时也可能收到通知，此时仍需继续等待。
        if (changed == pid && !WIFCONTINUED(status))
            break;
    }

    fg_pid = 0;
}

// 根据 waitpid 返回的状态更新作业表。只有进程终止时才删除记录。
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
        // fg 可能已将任务设为前台，不能用稍后到达的恢复通知覆盖它。
        if (job->state == STOPPED){
            job->state = BG;
        }
    }
}

// 分别注册子进程状态通知和键盘信号的处理函数。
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

// 将 Ctrl+C 和 Ctrl+Z 产生的信号转发给 Shell 正在等待的进程组。
static void signal_handler(int sig){
    // kill 失败时会改写 errno，返回前恢复被中断代码的错误信息。
    int saved_errno = errno;
    pid_t pid = fg_pid;

    if (pid > 0){
        // 子进程的 PID 也是组号，取负值表示向整个进程组发送信号。
        kill(-pid, sig);
    }

    errno = saved_errno;
}

// 非阻塞地处理所有待报告的状态变化，回收已终止的子进程。
static void reap_jobs(void){
    int status;
    pid_t pid;

    // 多个子进程的 SIGCHLD 可能合并为一次通知，因此要循环检查。
    while ((pid = waitpid(-1, &status,
           WNOHANG | WUNTRACED | WCONTINUED)) > 0){
        update_job_status(pid, status);
    }
}

// 用 SIGCHLD 唤醒 pselect，作业表的更新留在正常执行流程中。
static void child_notice(int sig){
    (void)sig;
}

// 等待标准输入就绪。若等待被信号打断，先检查子进程状态再继续等待。
static void wait_input(void){
    sigset_t block, old;

    sigemptyset(&block);
    sigaddset(&block, SIGCHLD);

    // 先屏蔽 SIGCHLD，避免在检查完子进程、尚未开始等待时错过通知。
    if (sigprocmask(SIG_BLOCK, &block, &old) == -1){
        perror("sigprocmask");
        exit(1);
    }

    for (;;){
        reap_jobs();

        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);

        // pselect 将恢复原信号掩码和进入等待合为一个原子操作。
        int n = pselect(STDIN_FILENO + 1, &fds,
                        NULL, NULL, NULL, &old);

        if (n > 0)
            break;

        if (n < 0 && errno != EINTR){
            perror("pselect");
            exit(1);
        }
    }

    // pselect 返回后 SIGCHLD 仍被屏蔽，离开本函数前恢复原掩码。
    if (sigprocmask(SIG_SETMASK, &old, NULL) == -1){
        perror("sigprocmask");
        exit(1);
    }
}
