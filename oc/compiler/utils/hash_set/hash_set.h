/**
 * Author: Jack Robbins
 * This header file defines the data structures and APIs needed for the generalized hash set
 */

#ifndef HASH_SET_H
#define HASH_SET_H

#include <sys/types.h>
#include <stdlib.h>

/**
 * We define a starting offset basis, an FNV_PRIME, and two
 * finalizer constants for the avalance finalizer
 */
#define OFFSET_BASIS 14695981039346656037ULL
#define FNV_PRIME 1099511628211ULL
#define FINALIZER_CONSTANT_1 0xff51afd7ed558ccdULL
#define FINALIZER_CONSTANT_2 0xc4ceb9fe1a85ec53ULL

/**
 * Define the needed key value pair struct and hash set struct
 */
typedef struct key_value_pair_t key_value_pair_t;
typedef struct hash_set_t hash_set_t;

/**
 * A key value pair simply holds a generic key and value pointer
 */
struct key_value_pair_t {
	void* key;
	void* value;
	/**
	 * We need this to be able to crawl collision nodes
	 */
	key_value_pair_t* next;
};

/**
 * The hash set itself is made up of a set of keyvalue pairs
 */
struct hash_set_t {
	/**
	 * The generic pointer hash set and the overall keyspace that is
	 * defined at runtime
	 */
	key_value_pair_t** hash_set;
	int32_t keyspace;

	/**
	 * The hash function. This needs to be defined by
	 * the user whenever we create a new hash set
	 */
	u_int64_t (*hash_function)(void*, int32_t);
};

/**
 * Generic macro to wipe out a hash set with all default values
 */
#define INITIALIZE_BLANK_HASH_SET {NULL, 0, NULL}

/**
 * Create a hash set with a given keyspace and predefined hash function
 */
hash_set_t hash_set_alloc(u_int64_t (*hash_function)(void*, int32_t), int32_t keyspace);

/**
 * Insert a key/value pair into the hash set. The function returns 1 if there was a collision,
 * 0 if not. This may be used for collision counting and performance monitoring
 */
int32_t hash_set_insert(hash_set_t* hash_set, void* key, void* value);

/**
 * Retrieve the value with the given key. Returns NULL if nothing could be retrieved
 */
void* hash_set_get(hash_set_t* hash_set, void* key);

/**
 * Determine whether or not the given hash set contains the given key or not
 */
u_int8_t hash_set_contains_key(hash_set_t* hash_set, void* key);

/**
 * A generic string hash that callers can default to. Uses the 
 * FNV-1a 64 bit hash:
 */
u_int64_t hash_string_FNV_1a64(char* string, int32_t keyspace);

/**
 * A generic pointer hash that callers can default to. Uses the 
 * FNV-1a 64 bit hash
 */
u_int64_t hash_pointer_FNV_1a64(void* pointer, int32_t keyspace);

/**
 * Free all memory related to the hash set
 */
void hash_set_dealloc(hash_set_t* hash_set);

#endif /* HASH_SET_H */
