#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>
#include <sys/ioctl.h>

#define KB (1024)
#define MB (1024 * KB)
#define ITERATIONS 100000000
#define MATRIX_SIZE 512
#define NUM_THREADS 4

typedef struct {
    char test_name[100];
    double time_ms;
    double operations_per_sec;
    long long cache_misses;
    long long cache_references;
    double miss_rate;
} BenchmarkResult;

BenchmarkResult results[30];
int result_count = 0;

// Performance counters
int perf_fd_misses = -1;
int perf_fd_refs = -1;

void setup_perf_counters() {
    struct perf_event_attr pe_misses, pe_refs;
    
    memset(&pe_misses, 0, sizeof(pe_misses));
    pe_misses.type = PERF_TYPE_HARDWARE;
    pe_misses.size = sizeof(pe_misses);
    pe_misses.config = PERF_COUNT_HW_CACHE_MISSES;
    pe_misses.disabled = 1;
    pe_misses.exclude_kernel = 1;
    pe_misses.exclude_hv = 1;
    
    memset(&pe_refs, 0, sizeof(pe_refs));
    pe_refs.type = PERF_TYPE_HARDWARE;
    pe_refs.size = sizeof(pe_refs);
    pe_refs.config = PERF_COUNT_HW_CACHE_REFERENCES;
    pe_refs.disabled = 1;
    pe_refs.exclude_kernel = 1;
    pe_refs.exclude_hv = 1;
    
    perf_fd_misses = syscall(__NR_perf_event_open, &pe_misses, 0, -1, -1, 0);
    perf_fd_refs = syscall(__NR_perf_event_open, &pe_refs, 0, -1, -1, 0);
}

void start_perf_counters() {
    if (perf_fd_misses != -1) {
        ioctl(perf_fd_misses, PERF_EVENT_IOC_RESET, 0);
        ioctl(perf_fd_misses, PERF_EVENT_IOC_ENABLE, 0);
    }
    if (perf_fd_refs != -1) {
        ioctl(perf_fd_refs, PERF_EVENT_IOC_RESET, 0);
        ioctl(perf_fd_refs, PERF_EVENT_IOC_ENABLE, 0);
    }
}

void stop_perf_counters(long long *misses, long long *refs) {
    if (perf_fd_misses != -1) {
        ioctl(perf_fd_misses, PERF_EVENT_IOC_DISABLE, 0);
        read(perf_fd_misses, misses, sizeof(*misses));
    }
    if (perf_fd_refs != -1) {
        ioctl(perf_fd_refs, PERF_EVENT_IOC_DISABLE, 0);
        read(perf_fd_refs, refs, sizeof(*refs));
    }
}

void save_result(const char *name, double time_ms, double ops_per_sec, 
                 long long misses, long long refs) {
    strcpy(results[result_count].test_name, name);
    results[result_count].time_ms = time_ms;
    results[result_count].operations_per_sec = ops_per_sec;
    results[result_count].cache_misses = misses;
    results[result_count].cache_references = refs;
    results[result_count].miss_rate = refs > 0 ? (100.0 * misses / refs) : 0;
    result_count++;
}

// ============================================================================
// TEST 1-2: Sequential vs Random Access
// ============================================================================

void test_sequential_access() {
    size_t array_size = 64 * MB;
    char *data = (char*)malloc(array_size);
    memset(data, 0, array_size);
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    volatile long sum = 0;
    for (size_t i = 0; i < array_size; i += 64) {
        sum += data[i];
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("Sequential Access", time_ms, (array_size / 64) / (time_ms / 1000.0),
                misses, refs);
    
    free(data);
}

void test_random_access() {
    size_t array_size = 64 * MB;
    char *data = (char*)malloc(array_size);
    memset(data, 0, array_size);
    
    size_t num_accesses = array_size / 64;
    size_t *indices = (size_t*)malloc(num_accesses * sizeof(size_t));
    srand(time(NULL));
    for (size_t i = 0; i < num_accesses; i++) {
        indices[i] = (rand() % (array_size / 64)) * 64;
    }
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    volatile long sum = 0;
    for (size_t i = 0; i < num_accesses; i++) {
        sum += data[indices[i]];
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("Random Access", time_ms, num_accesses / (time_ms / 1000.0),
                misses, refs);
    
    free(data);
    free(indices);
}

// ============================================================================
// TEST 3: Stride Pattern (Cache Line Effects)
// ============================================================================

void test_stride_patterns() {
    size_t array_size = 32 * MB;
    int *data = (int*)malloc(array_size);
    memset(data, 0, array_size);
    
    int strides[] = {1, 2, 4, 8, 16, 32, 64, 128};
    int num_strides = sizeof(strides) / sizeof(strides[0]);
    
    for (int s = 0; s < num_strides; s++) {
        int stride = strides[s];
        int count = (array_size / sizeof(int)) / stride;
        
        long long misses, refs;
        struct timespec start, end;
        
        start_perf_counters();
        clock_gettime(CLOCK_MONOTONIC, &start);
        
        volatile long sum = 0;
        for (int iter = 0; iter < 100; iter++) {
            for (int i = 0; i < count; i++) {
                sum += data[i * stride];
            }
        }
        
        clock_gettime(CLOCK_MONOTONIC, &end);
        stop_perf_counters(&misses, &refs);
        
        double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                         (end.tv_nsec - start.tv_nsec) / 1000000.0;
        
        char name[100];
        sprintf(name, "Stride Pattern: %d", stride);
        save_result(name, time_ms, (count * 100.0) / (time_ms / 1000.0),
                    misses, refs);
    }
    
    free(data);
}

// ============================================================================
// TEST 4: Cache Miss with Delays
// ============================================================================

void test_cache_miss_with_delays() {
    size_t array_size = 64 * MB; 
    char *data = (char*)malloc(array_size);
    memset(data, 0, array_size);
    
    size_t num_accesses = 1000000; 
    size_t *indices = (size_t*)malloc(num_accesses * sizeof(size_t));

    srand(time(NULL));
    for (size_t i = 0; i < num_accesses; i++) {
        indices[i] = (rand() % (array_size / 64)) * 64;
    }
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    volatile long sum = 0;
    for (size_t i = 0; i < num_accesses; i++) {
        sum += data[indices[i]];
        for (volatile int d = 0; d < 10; d++); 
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("Cache Miss + Delay", time_ms, num_accesses / (time_ms / 1000.0),
                misses, refs);
    
    free(data);
    free(indices);
}

// ============================================================================
// TEST 5: Conflict Misses (Cache Associativity)
// ============================================================================

void test_conflict_misses() {
    size_t array_size = 64 * MB;
    int *data = (int*)malloc(array_size);
    memset(data, 0, array_size);
    
    int cache_line = 64;
    int l1_size = 32 * 1024;
    int stride = l1_size / sizeof(int);
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    volatile long sum = 0;
    for (int iter = 0; iter < 10000; iter++) {
        for (int i = 0; i < 16; i++) {
            sum += data[i * stride];
        }
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("Conflict Misses", time_ms, (16 * 10000.0) / (time_ms / 1000.0),
                misses, refs);
    
    free(data);
}

// ============================================================================
// TEST 6-7: False Sharing
// ============================================================================

typedef struct {
    long counter;
    char padding[56];
} PaddedCounter;

typedef struct {
    long counter;
} UnpaddedCounter;

void* padded_increment(void* arg) {
    PaddedCounter* counter = (PaddedCounter*)arg;
    for (int i = 0; i < ITERATIONS / NUM_THREADS; i++) {
        counter->counter++;
    }
    return NULL;
}

void* unpadded_increment(void* arg) {
    UnpaddedCounter* counter = (UnpaddedCounter*)arg;
    for (int i = 0; i < ITERATIONS / NUM_THREADS; i++) {
        counter->counter++;
    }
    return NULL;
}

void test_false_sharing() {
    UnpaddedCounter counters[NUM_THREADS];
    memset(counters, 0, sizeof(counters));
    pthread_t threads[NUM_THREADS];
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_create(&threads[i], NULL, unpadded_increment, &counters[i]);
    }
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_join(threads[i], NULL);
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("False Sharing (no padding)", time_ms, ITERATIONS / (time_ms / 1000.0),
                misses, refs);
}

void test_no_false_sharing() {
    PaddedCounter counters[NUM_THREADS];
    memset(counters, 0, sizeof(counters));
    pthread_t threads[NUM_THREADS];
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_create(&threads[i], NULL, padded_increment, &counters[i]);
    }
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_join(threads[i], NULL);
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("No False Sharing (padded)", time_ms, ITERATIONS / (time_ms / 1000.0),
                misses, refs);
}

// ============================================================================
// TEST 8-9: Matrix Multiplication
// ============================================================================

void matrix_multiply_ijk(double A[MATRIX_SIZE][MATRIX_SIZE], 
                         double B[MATRIX_SIZE][MATRIX_SIZE],
                         double C[MATRIX_SIZE][MATRIX_SIZE]) {
    for (int i = 0; i < MATRIX_SIZE; i++) {
        for (int j = 0; j < MATRIX_SIZE; j++) {
            C[i][j] = 0;
            for (int k = 0; k < MATRIX_SIZE; k++) {
                C[i][j] += A[i][k] * B[k][j];
            }
        }
    }
}

void matrix_multiply_ikj(double A[MATRIX_SIZE][MATRIX_SIZE], 
                         double B[MATRIX_SIZE][MATRIX_SIZE],
                         double C[MATRIX_SIZE][MATRIX_SIZE]) {
    memset(C, 0, sizeof(double) * MATRIX_SIZE * MATRIX_SIZE);
    for (int i = 0; i < MATRIX_SIZE; i++) {
        for (int k = 0; k < MATRIX_SIZE; k++) {
            for (int j = 0; j < MATRIX_SIZE; j++) {
                C[i][j] += A[i][k] * B[k][j];
            }
        }
    }
}

void test_matrix_multiplication() {
    double (*A)[MATRIX_SIZE] = malloc(sizeof(double[MATRIX_SIZE][MATRIX_SIZE]));
    double (*B)[MATRIX_SIZE] = malloc(sizeof(double[MATRIX_SIZE][MATRIX_SIZE]));
    double (*C)[MATRIX_SIZE] = malloc(sizeof(double[MATRIX_SIZE][MATRIX_SIZE]));
    
    for (int i = 0; i < MATRIX_SIZE; i++) {
        for (int j = 0; j < MATRIX_SIZE; j++) {
            A[i][j] = (double)rand() / RAND_MAX;
            B[i][j] = (double)rand() / RAND_MAX;
        }
    }
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    matrix_multiply_ijk(A, B, C);
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("Matrix Multiply (i-j-k)", time_ms,
                (2.0 * MATRIX_SIZE * MATRIX_SIZE * MATRIX_SIZE) / (time_ms / 1000.0),
                misses, refs);
    
    free(A); free(B); free(C);
}

void test_matrix_multiplication_optimized() {
    double (*A)[MATRIX_SIZE] = malloc(sizeof(double[MATRIX_SIZE][MATRIX_SIZE]));
    double (*B)[MATRIX_SIZE] = malloc(sizeof(double[MATRIX_SIZE][MATRIX_SIZE]));
    double (*C)[MATRIX_SIZE] = malloc(sizeof(double[MATRIX_SIZE][MATRIX_SIZE]));
    
    for (int i = 0; i < MATRIX_SIZE; i++) {
        for (int j = 0; j < MATRIX_SIZE; j++) {
            A[i][j] = (double)rand() / RAND_MAX;
            B[i][j] = (double)rand() / RAND_MAX;
        }
    }
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    matrix_multiply_ikj(A, B, C);
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("Matrix Multiply (i-k-j)", time_ms,
                (2.0 * MATRIX_SIZE * MATRIX_SIZE * MATRIX_SIZE) / (time_ms / 1000.0),
                misses, refs);
    
    free(A); free(B); free(C);
}

// ============================================================================
// TEST 10-11: Atomic vs Volatile
// ============================================================================

atomic_long atomic_counter = 0;
volatile long volatile_counter = 0;

void* atomic_worker(void* arg) {
    for (int i = 0; i < ITERATIONS / NUM_THREADS; i++) {
        atomic_fetch_add(&atomic_counter, 1);
    }
    return NULL;
}

void* volatile_worker(void* arg) {
    for (int i = 0; i < ITERATIONS / NUM_THREADS; i++) {
        volatile_counter++;
    }
    return NULL;
}

void test_atomic_operations() {
    pthread_t threads[NUM_THREADS];
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_create(&threads[i], NULL, atomic_worker, NULL);
    }
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_join(threads[i], NULL);
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    save_result("Atomic Operations", time_ms, ITERATIONS / (time_ms / 1000.0),
                misses, refs);
}

void test_volatile_operations() {
    volatile_counter = 0;
    pthread_t threads[NUM_THREADS];
    
    long long misses, refs;
    struct timespec start, end;
    
    start_perf_counters();
    clock_gettime(CLOCK_MONOTONIC, &start);
    
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_create(&threads[i], NULL, volatile_worker, NULL);
    }
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_join(threads[i], NULL);
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end);
    stop_perf_counters(&misses, &refs);
    
    double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                     (end.tv_nsec - start.tv_nsec) / 1000000.0;
    
    printf("Volatile Counter Value: %ld (Expected: %d)\n", volatile_counter, ITERATIONS);

    save_result("Volatile Operations", time_ms, ITERATIONS / (time_ms / 1000.0),
                misses, refs);
}

// ============================================================================
// TEST 12: Cache Size Effects
// ============================================================================

void test_cache_size_effects() {
    size_t sizes[] = {4*KB, 32*KB, 256*KB, 2*MB, 16*MB};
    
    for (int s = 0; s < 5; s++) {
        size_t size = sizes[s];
        int *data = (int*)malloc(size);
        int count = size / sizeof(int);
        
        for (int i = 0; i < count; i++) {
            data[i] = i;
        }
        
        long long misses, refs;
        struct timespec start, end;
        
        start_perf_counters();
        clock_gettime(CLOCK_MONOTONIC, &start);
        
        volatile long sum = 0;
        for (int iter = 0; iter < 1000; iter++) {
            for (int i = 0; i < count; i++) {
                sum += data[i];
            }
        }
        
        clock_gettime(CLOCK_MONOTONIC, &end);
        stop_perf_counters(&misses, &refs);
        
        double time_ms = (end.tv_sec - start.tv_sec) * 1000.0 + 
                         (end.tv_nsec - start.tv_nsec) / 1000000.0;
        
        char name[100];
        if (size < MB) {
            sprintf(name, "Cache Size: %zu KB", size / KB);
        } else {
            sprintf(name, "Cache Size: %zu MB", size / MB);
        }
        
        save_result(name, time_ms, (count * 1000.0) / (time_ms / 1000.0),
                    misses, refs);
        
        free(data);
    }
}

// ============================================================================
// Print Results
// ============================================================================

void print_results_table() {
    printf("\n");
    printf("╔═══════════════════════════════════════════════════════════════════════════════════════════════════════════════╗\n");
    printf("║ № │ Назва тесту                      │ Час (ms) │ Оп/сек        │ Cache Miss │ Cache Ref  │ Miss Rate (%%) ║\n");
    printf("╠═══════════════════════════════════════════════════════════════════════════════════════════════════════════════╣\n");
    
    for (int i = 0; i < result_count; i++) {
        printf("║%2d │ %-32s │%9.2f │%14.0f │%11lld │%11lld │%13.2f ║\n", 
               i + 1,
               results[i].test_name,
               results[i].time_ms,
               results[i].operations_per_sec,
               results[i].cache_misses,
               results[i].cache_references,
               results[i].miss_rate);
    }
}

// ============================================================================
// Main
// ============================================================================

int main() {
    printf("ДОСЛІДЖЕННЯ КЕШУ ПРОЦЕСОРА\n");
    printf("==========================\n\n");
    
    setup_perf_counters();
    
    if (perf_fd_misses == -1 || perf_fd_refs == -1) {
        printf("УВАГА: Не вдалося налаштувати perf counters.\n");
        printf("Запустіть: sudo sysctl -w kernel.perf_event_paranoid=-1\n\n");
    }
    
    test_sequential_access();
    test_random_access();
    test_stride_patterns();
    test_cache_miss_with_delays();
    test_conflict_misses();
    test_false_sharing();
    test_no_false_sharing();
    test_matrix_multiplication();
    test_matrix_multiplication_optimized();
    test_atomic_operations();
    test_volatile_operations();
    test_cache_size_effects();
    
    print_results_table();
    
    if (perf_fd_misses != -1) close(perf_fd_misses);
    if (perf_fd_refs != -1) close(perf_fd_refs);
    
    return 0;
}