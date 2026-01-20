# ProcX - Advanced Process Management System

ProcX is a robust, CLI-based process management tool developed in C for Linux environments. It demonstrates advanced operating system concepts including multi-threading, inter-process communication (IPC), and synchronization mechanisms.

## 🚀 Features

* **Process Creation:** Launch programs using `fork()` and `execvp()`.
* **Dual Execution Modes:**
    * **Attached:** The process is tied to the terminal session.
    * **Detached:** The process runs as a daemon (background) using `setsid()`.
* **Real-time Monitoring:** A dedicated monitor thread automatically detects and cleans up zombie processes.
* **IPC Mechanisms:**
    * **Shared Memory:** Maintains a central process table accessible by all instances.
    * **Semaphores:** Ensures thread-safe access to shared data (prevents race conditions).
    * **Message Queues:** Facilitates instant notifications between different terminal instances.
* **Process Control:** List active processes with details (PID, Command, Duration) and terminate them safely.

## 🛠️ Technologies Used

* **Language:** C (POSIX Standard)
* **Concurrency:** POSIX Threads (`pthread`)
* **IPC:** Shared Memory (`shm_open`), Message Queues (`mq_open`), Semaphores (`sem_open`)
* **System Calls:** `fork`, `execvp`, `waitpid`, `kill`, `mmap`

## 📦 Installation & Usage

### Prerequisites
* GCC Compiler
* Linux Environment (or WSL on Windows)
* Make

### 1. Compilation
To build the project, simply run:

```bash
make
