/**
 * Author: Jack Robbins
 * This header file defines the data structures and APIs needed for the generalized hash set
 */

#ifndef HASH_SET_H
#define HASH_SET_H

#include <sys/types.h>
#include <stdlib.h>

typedef struct hash_set_t hash_set_t;
struct hash_set_t {
	/**
	 * The generic pointer hash set and the overall keyspace that is
	 * defined at runtime
	 */
	void** hash_set;
	int32_t keyspace;

	/**
	 * The hash function. This needs to be defined by
	 * the user whenever we create a new hash set
	 */
	int32_t (*hash_function)(void*, int32_t);
};

/**
 * Generic macro to wipe out a hash set with all default values
 */
#define INITIALIZE_BLANK_HASH_SET {NULL, 0, NULL}

/**
 * Create a hash set with a given keyspace and predefined hash function
 */
hash_set_t hash_set_alloc(int32_t (*hash_function)(void*, int32_t), int32_t keyspace);

/**
 * Free all memory related to the hash set
 */
void hash_set_dealloc(hash_set_t* hash_set);

#endif /* HASH_SET_H */
