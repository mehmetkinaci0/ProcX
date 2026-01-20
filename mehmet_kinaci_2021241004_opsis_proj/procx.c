#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <semaphore.h>
#include <pthread.h>
#include <mqueue.h>
#include <errno.h>
#include <signal.h>
#include <time.h>

// Paylasilan bellek, semaphore ve message queue isimleri
#define SHM_NAME "/procx_shm"
#define SEM_NAME "/procx_sem"
#define MQ_NAME  "/procx_mq"

// Maksimum ayni anda tutulabilecek process sayisi
#define MAX_PROCESS 50

// Process'in calisma modu
typedef enum { ATTACHED = 0, DETACHED = 1 } ProcessMode;

// Process durumu
typedef enum { RUNNING = 0, TERMINATED = 1 } ProcessStatus;

// Tek bir process icin tutulacak bilgiler
typedef struct {
    pid_t pid;                 // Process ID
    pid_t owner_pid;           // Process'i baslatan programin PID'i
    char command[256];         // Calistirilan komut
    ProcessMode mode;          // Attached / Detached
    ProcessStatus status;      // Running / Terminated
    time_t start_time;         // Baslangic zamani
    int is_active;             // Aktif mi degil mi (1 / 0)
} ProcessInfo;

// Paylasilan bellek icindeki ana yapi
typedef struct {
    ProcessInfo processes[MAX_PROCESS]; // Process listesi
    int process_count;                  // Aktif process sayisi
} SharedData;

// Message Queue ile gonderilecek mesaj yapisi
typedef struct {
    long msg_type;      // Mesaj tipi (zorunlu alan)
    int command;        // 1: yeni process, 2: process sonlandi
    pid_t sender_pid;   // Mesaji gonderen PID
    pid_t target_pid;   // Hedef process PID
} Message;

// -------- GLOBAL DEGİSKENLER --------
SharedData *shared_mem = NULL; // Shared memory pointer
sem_t *semaphore = NULL;       // Semaphore pointer
mqd_t message_queue;           // Message queue tanimlayicisi
int shm_fd;                    // Shared memory file descriptor

// Thread ID'leri
pthread_t monitor_tid;         // Child process izleme thread'i
pthread_t ipc_tid;             // Message queue dinleyen thread

int app_running = 1;           // Program calismaya devam etsin mi?

// Fonksiyon prototipleri
void init_resources();
void cleanup_resources();
void *monitor_thread_func(void *arg);
void *ipc_thread_func(void *arg);
void start_new_process();
void list_processes();
void kill_process();
void exit_process();
void handle_sigint(int sig);

int main() {
    // CTRL+C yakalamak icin signal handler
    signal(SIGINT, handle_sigint);

    printf("Sistem baslatiliyor...\n");
    init_resources(); // Shared memory, semaphore ve mq olustur

    // Monitor thread (child process bitislerini izler)
    if (pthread_create(&monitor_tid, NULL, monitor_thread_func, NULL) != 0) {
        perror("Monitor thread olusturulamadi");
    }

    // IPC thread (message queue dinler)
    if (pthread_create(&ipc_tid, NULL, ipc_thread_func, NULL) != 0) {
        perror("IPC thread olusturulamadi");
    }

    // Ana menu dongusu
    int choice;
    while (app_running) {
        printf("\n--- ProcX v1.0 ---\n");
        printf("1. Yeni Program Calistir\n");
        printf("2. Calisan Programlari Listele\n");
        printf("3. Program Sonlandir\n");
        printf("0. Cikis\n");
        printf("Seciminiz: ");
        
        // Yanlis girisleri temizlemek icin kontrol
        if (scanf("%d", &choice) != 1) {
            while(getchar() != '\n');
            continue;
        }

        switch (choice) {
            case 1: start_new_process(); break; // Yeni process
            case 2: list_processes(); break;    // Listele
            case 3: kill_process(); break;      // Sonlandir
            case 0:
                exit_process(); break;          // Cikis
            default:
                printf("Gecersiz secim!\n");
        }
    }

    cleanup_resources(); // Kaynaklari temizle
    return 0;
}

// Shared memory, semaphore ve message queue olusturma
void init_resources() {
    // Shared memory ac
    shm_fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
    if (shm_fd == -1) { perror("SHM Open Error"); exit(1); }

    // Shared memory boyutunu ayarla
    ftruncate(shm_fd, sizeof(SharedData));

    // Shared memory map et
    shared_mem = mmap(NULL, sizeof(SharedData), PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (shared_mem == MAP_FAILED) { perror("Mmap Error"); exit(1); }

    // Semaphore olustur (baslangic degeri = 1)
    semaphore = sem_open(SEM_NAME, O_CREAT, 0666, 1);
    if (semaphore == SEM_FAILED) { perror("Sem Open Error"); exit(1); }

    // Message queue ayarlari
    struct mq_attr attr;
    attr.mq_flags = 0;
    attr.mq_maxmsg = 10;
    attr.mq_msgsize = sizeof(Message);
    attr.mq_curmsgs = 0;

    // Message queue olustur
    message_queue = mq_open(MQ_NAME, O_CREAT | O_RDWR, 0666, &attr);
    if (message_queue == (mqd_t)-1) { perror("MQ Open Error"); exit(1); }
}

// Program kapanirken kaynaklari serbest birak
void cleanup_resources() {
    if (shared_mem != NULL) munmap(shared_mem, sizeof(SharedData));
    if (shm_fd != -1) close(shm_fd);
    if (semaphore != NULL) sem_close(semaphore);
    if (message_queue != (mqd_t)-1) mq_close(message_queue);
}


void handle_sigint(int sig) {
    app_running = 0; // Ana donguyu durdur
}

// Child process'lerin bitisini kontrol eden thread
void *monitor_thread_func(void *arg) {
    int status;
    pid_t ended_pid;

    while (app_running) {
        sleep(2); // CPU'yu yormamak icin

        // Bitmis child var mi diye bak
        while ((ended_pid = waitpid(-1, &status, WNOHANG)) > 0) {
            printf("\n[MONITOR] Process %d sonlandi\n", ended_pid);

            sem_wait(semaphore); // Kritik bolge baslangici

            // Shared memory'de process'i bul
            for (int i = 0; i < MAX_PROCESS; i++) {
                if (shared_mem->processes[i].is_active &&
                    shared_mem->processes[i].pid == ended_pid) {

                    shared_mem->processes[i].is_active = 0;
                    shared_mem->processes[i].status = TERMINATED;

                    if (shared_mem->process_count > 0)
                        shared_mem->process_count--;
                    break;
                }
            }

            // IPC icin mesaj gonder
            Message msg;
            msg.msg_type = 1;
            msg.command = 2; // process sonlandi
            msg.sender_pid = getpid();
            msg.target_pid = ended_pid;
            mq_send(message_queue, (char*)&msg, sizeof(Message), 0);

            sem_post(semaphore); // Kritik bolge bitisi
        }
    }
    return NULL;
}

// Message queue dinleyen thread
void *ipc_thread_func(void *arg) {
    Message msg;

    while (app_running) {
        // Mesaj gelene kadar bekler
        if (mq_receive(message_queue, (char*)&msg, sizeof(Message), NULL) >= 0) {

            // Kendi gonderdigimiz mesaji yazdirma
            if (msg.sender_pid == getpid())
                continue;

            if (msg.command == 1) {
                printf("\n[IPC] Yeni process basladi: PID %d\nSeciminiz: ", msg.target_pid);
            } else if (msg.command == 2) {
                printf("\n[IPC] Process sonlandi: PID %d\nSeciminiz: ", msg.target_pid);
            }
            fflush(stdout);
        }
    }
    return NULL;
}

// Yeni bir process baslatir
void start_new_process() {
    char cmd_buffer[256];
    int mode_input;

    printf("Calistirilacak komutu girin: ");

    // Onceki newline temizle
    int c;
    while ((c = getchar()) != '\n' && c != EOF);

    fgets(cmd_buffer, 256, stdin);
    cmd_buffer[strcspn(cmd_buffer, "\n")] = 0; 

    printf("Mod secin (0: Attached, 1: Detached): ");
    scanf("%d", &mode_input);

    ProcessMode mode = (mode_input == 1) ? DETACHED : ATTACHED;

    pid_t pid = fork();

    if (pid == 0) {
        // Child process
        if (mode == DETACHED)
            setsid(); 

        char *args[64];
        char *token = strtok(cmd_buffer, " ");
        int i = 0;
        while (token != NULL) {
            args[i++] = token;
            token = strtok(NULL, " ");
        }
        args[i] = NULL;

        execvp(args[0], args); // Programi calistir
        perror("Exec hatasi");
        exit(1);
    } else if (pid > 0) {
        // Parent process
        sem_wait(semaphore);

        if (shared_mem->process_count < MAX_PROCESS) {
            // Bos slot bul
            for (int k = 0; k < MAX_PROCESS; k++) {
                if (!shared_mem->processes[k].is_active) {
                    shared_mem->processes[k].pid = pid;
                    shared_mem->processes[k].owner_pid = getpid();
                    strcpy(shared_mem->processes[k].command, cmd_buffer);
                    shared_mem->processes[k].mode = mode;
                    shared_mem->processes[k].status = RUNNING;
                    shared_mem->processes[k].start_time = time(NULL);
                    shared_mem->processes[k].is_active = 1;
                    shared_mem->process_count++;
                    break;
                }
            }

            printf("[SUCCESS] Process baslatildi: PID %d\n", pid);

            // IPC mesaji gonder
            Message msg = {1, 1, getpid(), pid};
            mq_send(message_queue, (char*)&msg, sizeof(Message), 0);
        }
        sem_post(semaphore);
    }
}

// Calisan process'leri listeler
void list_processes() {
    sem_wait(semaphore);

    printf("\nPID      Command                   Mode       Owner    Time\n");
    printf("--------------------------------------------------------------\n");

    time_t now = time(NULL);
    int count = 0;

    for (int i = 0; i < MAX_PROCESS; i++) {
        if (shared_mem->processes[i].is_active) {
            double elapsed = difftime(now, shared_mem->processes[i].start_time);
            printf("%-8d %-25s %-10s %-8d %.0fs\n",
                shared_mem->processes[i].pid,
                shared_mem->processes[i].command,
                shared_mem->processes[i].mode == DETACHED ? "Detached" : "Attached",
                shared_mem->processes[i].owner_pid,
                elapsed);
            count++;
        }
    }

    if (count == 0)
        printf("Calisan process yok.\n");

    sem_post(semaphore);
}

// Secilen process'i sonlandirir
void kill_process() {
    int target_pid;
    printf("Sonlandirilacak PID: ");
    scanf("%d", &target_pid);

    sem_wait(semaphore);

    for (int i = 0; i < MAX_PROCESS; i++) {
        if (shared_mem->processes[i].is_active &&
            shared_mem->processes[i].pid == target_pid) {

            kill(target_pid, SIGTERM); // Process'e sinyal gonder
            shared_mem->processes[i].is_active = 0;
            shared_mem->processes[i].status = TERMINATED;
            shared_mem->process_count--;

            Message msg = {1, 2, getpid(), target_pid};
            mq_send(message_queue, (char*)&msg, sizeof(Message), 0);
            break;
        }
    }
    sem_post(semaphore);
}

// Cikis 
void exit_process(){

    app_running = 0;
    printf("Cikis yapiliyor ve attached surecler sonlandiriliyor...\n");

    sem_wait(semaphore);
    pid_t my_pid = getpid(); // Kendi ID bulma

    for (int i = 0; i < MAX_PROCESS; i++) {
        if (shared_mem->processes[i].is_active &&
            shared_mem->processes[i].owner_pid == my_pid &&
            shared_mem->processes[i].mode == ATTACHED) { // Attached modu bulma

            kill(shared_mem->processes[i].pid, SIGTERM); // Attached modu bitirme

            printf("[CLEANUP] SIGTERM gonderildi: PID %d\n",
                   shared_mem->processes[i].pid);
        }
    }
    sem_post(semaphore);

}
