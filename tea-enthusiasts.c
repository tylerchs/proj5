#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#include <stdbool.h>
#include <errno.h>

#define STUDENT_NAME "Tyler Smith"

#define NUM_INGREDIENTS   9
#define NUM_LEAVES        3 
#define NUM_ENTHUSIASTS   18
#define INITIAL_POUCHES   4
#define MIN_RESTOCK       1
#define MAX_RESTOCK       10
#define MIN_RECIPES       15
#define MAX_RECIPES       25

#define RED   "\033[0;31m"
#define GREEN "\033[0;92m"
#define RESET "\033[0m"

// leaves first, then other ingredients
static const char *ingredient_names[NUM_INGREDIENTS] = {
    "white tea leaf", "green tea leaf", "oolong",
    "chamomile", "peppermint oil", "hibiscus",
    "puffed rice", "spice", "dried berries"
};

// shared state protected by table_lock
static int  pouches[NUM_INGREDIENTS];        // pouches on the table
static int  waiting[NUM_INGREDIENTS];           // enthusiasts blocked on each ingredient
static bool restock_requested[NUM_INGREDIENTS]; // supplier already signaled
static bool done = false;                    // set when all enthusiasts finish

static pthread_mutex_t table_lock = PTHREAD_MUTEX_INITIALIZER;
static sem_t need_restock[NUM_INGREDIENTS];     // supplier sleeps here
static sem_t restocked[NUM_INGREDIENTS];        // enthusiasts sleep here

typedef struct {
    int id;        // ingrdient index (supplier) or enthusiast number
    unsigned int seed;   // per-thread seed for rand_r
} thread_arg_t;

// random int in [lo, hi]
static int rand_between(unsigned int *seed, int lo, int hi)
{
    return lo + (int)(rand_r(seed) % (unsigned int)(hi - lo + 1));
}

static void *supplier(void *arg)
{
    thread_arg_t *a = (thread_arg_t *)arg;
    int i = a->id;
    int k;

    pthread_mutex_lock(&table_lock);
    pouches[i] = INITIAL_POUCHES;
    printf("Supplier of %s initialized with %d pouches\n",
           ingredient_names[i], INITIAL_POUCHES);
    pthread_mutex_unlock(&table_lock);

    for (;;) {
        //sleep until an enthusiast finds this ingredient empty
        sem_wait(&need_restock[i]);

        pthread_mutex_lock(&table_lock);
        if (done) {     // woken by main for shutdown
            pthread_mutex_unlock(&table_lock);
            break;
        }
        printf("Supplier of %s woke up to restock\n", ingredient_names[i]);
        {
            int added = rand_between(&a->seed, MIN_RESTOCK, MAX_RESTOCK);
            pouches[i] += added;
            printf(RED "Supplier added %d %s pouches to the table (now %d)" RESET "\n",
                   added, ingredient_names[i], pouches[i]);
        }
        restock_requested[i] = false;

        // wake every waiting enthusiast
        for (k = 0; k < waiting[i]; k++)
            sem_post(&restocked[i]);
        waiting[i] = 0;
        pthread_mutex_unlock(&table_lock);
    }
    return NULL;
}

// take one pouch of ingredient i, blocking until restocked if empty
static void take_ingredient(int id, int i)
{
    pthread_mutex_lock(&table_lock);
    while (pouches[i] == 0) {   //recheck after wakeup, another thread may grab it first
        waiting[i]++;
        if (!restock_requested[i]) {
            restock_requested[i] = true;
            sem_post(&need_restock[i]);
        }
        pthread_mutex_unlock(&table_lock); // never sleep holding the lock
        sem_wait(&restocked[i]);
        pthread_mutex_lock(&table_lock);
    }
    pouches[i]--;
    printf("Enthusiast %d took %s (%d left)\n", id, ingredient_names[i], pouches[i]);
    pthread_mutex_unlock(&table_lock);
}

static void *enthusiast(void *arg)
{
    thread_arg_t *a = (thread_arg_t *)arg;
    int id = a->id;
    int total = rand_between(&a->seed, MIN_RECIPES, MAX_RECIPES);
    int r, i;

    for (r = 1; r <= total; r++) {
        bool in_recipe[NUM_INGREDIENTS] = { false };
        int leaves = rand_between(&a->seed, 1, 2);
        int others = rand_between(&a->seed, 1, 4);
        int picked = 0;
        bool first = true;
        // 1-2 distinct tea leaves
        while (picked < leaves) {
            int x = rand_between(&a->seed, 0, NUM_LEAVES - 1);
            if (!in_recipe[x]) { in_recipe[x] = true; picked++; }
        }
        // 1-4 distinct other ingredients
        picked = 0;
        while (picked < others) {
            int x = rand_between(&a->seed, NUM_LEAVES, NUM_INGREDIENTS - 1);
            if (!in_recipe[x]) { in_recipe[x] = true; picked++; }
        }

        pthread_mutex_lock(&table_lock);   // keep the recipe line from interleaving
        printf("Enthusiast %d recipe %d/%d: ", id, r, total);
        for (i = 0; i < NUM_INGREDIENTS; i++) {
            if (in_recipe[i]) {
                printf("%s%s", first ? "" : ", ", ingredient_names[i]);
                first = false;
            }
        }
        printf("\n");
        pthread_mutex_unlock(&table_lock);

        // fixed acquisition order (by index) to avoid circular wait
        for (i = 0; i < NUM_INGREDIENTS; i++)
            if (in_recipe[i]) {
                take_ingredient(id, i);
            }

        pthread_mutex_lock(&table_lock);
        printf(GREEN "Enthusiast %d prepared tea %d/%d" RESET "\n", id, r, total);
        pthread_mutex_unlock(&table_lock);

        usleep(rand_r(&a->seed) % 5000);   
    }
    return NULL;
}

int main(void)
{
    pthread_t suppliers[NUM_INGREDIENTS];
    pthread_t enthusiasts[NUM_ENTHUSIASTS];
    thread_arg_t sup_args[NUM_INGREDIENTS];
    thread_arg_t ent_args[NUM_ENTHUSIASTS];
    unsigned int base = (unsigned int)time(NULL);
    int i;

    // line buffer
    setvbuf(stdout, NULL, _IOLBF, 0);   

    for (i = 0; i < NUM_INGREDIENTS; i++) {
        pouches[i] = 0;
        waiting[i] = 0;
        restock_requested[i] = false;
        if (sem_init(&need_restock[i], 0, 0) != 0 ||
            sem_init(&restocked[i], 0, 0) != 0) {
            perror("sem_init");
            return EXIT_FAILURE;
        }
    }

    printf("CS 370 Project 5 - Tea Enthusiast Problem - Solved by %s\n\n", STUDENT_NAME);

    for (i = 0; i < NUM_INGREDIENTS; i++) {
        sup_args[i].id = i;
        sup_args[i].seed = base ^ (unsigned int)(1000 + i * 7919);
        if (pthread_create(&suppliers[i], NULL, supplier, &sup_args[i]) != 0) {
            perror("pthread_create supplier");
            return EXIT_FAILURE;
        }
    }
    usleep(10000);   // let suppliers stock the table first
    printf("\n");

    for (i = 0; i < NUM_ENTHUSIASTS; i++) {
        ent_args[i].id = i + 1;
        ent_args[i].seed = base ^ (unsigned int)(50000 + i * 104729);
        if (pthread_create(&enthusiasts[i], NULL, enthusiast, &ent_args[i]) != 0) {
            perror("pthread_create enthusiast");
            return EXIT_FAILURE;
        }
    }

    for (i = 0; i < NUM_ENTHUSIASTS; i++)
        pthread_join(enthusiasts[i], NULL);

    printf("All enthusiasts are done!\n");

    // signal suppliers to exit
    pthread_mutex_lock(&table_lock);
    done = true;
    pthread_mutex_unlock(&table_lock);
    for (i = 0; i < NUM_INGREDIENTS; i++)
        sem_post(&need_restock[i]);
    for (i = 0; i < NUM_INGREDIENTS; i++)
        pthread_join(suppliers[i], NULL);

    for (i = 0; i < NUM_INGREDIENTS; i++) {
        sem_destroy(&need_restock[i]);
        sem_destroy(&restocked[i]);
    }
    pthread_mutex_destroy(&table_lock);
    return EXIT_SUCCESS;
}
