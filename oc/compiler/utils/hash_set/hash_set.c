/**
 * Author: Jack Robbins
 * This C file implements the APIs for the general hash set as defined in the header file
 */

#include "hash_set.h"

/**
 * Create a hash set with a given keyspace and predefined hash function
 */
hash_set_t hash_set_alloc(int32_t (*hash_function)(void*, int32_t), int32_t keyspace){
	hash_set_t hash_set = INITIALIZE_BLANK_HASH_SET;

	/**
	 * Populate the keyspace and hashser, and allocate the needed space
	 */
	hash_set.keyspace = keyspace;
	hash_set.hash_set = calloc(keyspace, sizeof(key_value_pair_t));
	hash_set.hash_function = hash_function;

	return hash_set;
}


/**
 * Free all memory related to the hash set
 */
void hash_set_dealloc(hash_set_t* hash_set){
	free(hash_set->hash_set);
	*hash_set = (hash_set_t)INITIALIZE_BLANK_HASH_SET;
}
