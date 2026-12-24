/**
 * Author: Jack Robbins
 * This C file implements the APIs for the general hash set as defined in the header file
 */

#include "hash_set.h"
#include <sys/types.h>

/**
 * Create a hash set with a given keyspace and predefined hash function
 */
hash_set_t hash_set_alloc(u_int64_t (*hash_function)(void*, int32_t), int32_t keyspace){
	hash_set_t hash_set = INITIALIZE_BLANK_HASH_SET;

	/**
	 * Populate the keyspace and hashser, and allocate the needed space
	 */
	hash_set.keyspace = keyspace;
	hash_set.hash_set = calloc(keyspace, sizeof(key_value_pair_t*));
	hash_set.hash_function = hash_function;

	return hash_set;
}


/**
 * Insert a key/value pair into the hash set. The function returns 1 if there was a collision,
 * 0 if not. This may be used for collision counting and performance monitoring
 */
int32_t hash_set_insert(hash_set_t* hash_set, void* key, void* value){
	/**
	 * First we'll use the predefined hash to get the hash value
	 */
	u_int64_t hash = hash_set->hash_function(key, hash_set->keyspace);

	/**
	 * Create space and store the KV pair
	 */
	key_value_pair_t* pair = calloc(1, sizeof(key_value_pair_t));
	pair->key = key;
	pair->value = value;

	/**
	 * If the cursor is NULL, then this slot is unoccupied and we
	 * can slot in the new pair. Otherwise, we'll need to drill
	 * down using the "next" field to get the end and insert there
	 */
	key_value_pair_t* cursor = hash_set->hash_set[hash];
	if(cursor == NULL){
		hash_set->hash_set[hash] = pair;
		return 0;

	} else {
		while(cursor->next != NULL){
			cursor = cursor->next;
		}

		cursor->next = pair;
		return 1;
	}
}


/**
 * Retrieve the value with the given key. Returns NULL if nothing could be retrieved
 */
void* hash_set_get(hash_set_t* hash_set, void* key){
	/**
	 * Get the hash we're looking for and use it to get the given pair
	 */
	u_int64_t hash = hash_set->hash_function(key, hash_set->keyspace);
	key_value_pair_t* current = hash_set->hash_set[hash];

	/**
	 * So long as the current pointer isn't NULL we'll keep searching. We
	 * can only return for an exact value match on the key pointer
	 */
	while(current != NULL){
		if(current->key == key){
			return current->value;
		}

		current = current->next;
	}

	/**
	 * If we got here then we've found nothing at all
	 */
	return NULL;
}


/**
 * Free all memory related to the hash set
 */
void hash_set_dealloc(hash_set_t* hash_set){
	free(hash_set->hash_set);
	*hash_set = (hash_set_t)INITIALIZE_BLANK_HASH_SET;
}
