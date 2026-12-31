/**
 * Author: Jack Robbins
 * This C file implements the APIs for the general hash set as defined in the header file
 */

#include "hash_set.h"
#include <stdio.h>
#include <sys/types.h>
#include "../constants.h"

/**
 * Trigger a fatal internal compiler error panic with the given message
 * 
 * NOTE: THIS WILL CRASH THE PROGRAM DELIBERATELY
 */
static inline void trigger_ice_panic(char* message){
	fprintf(stderr, "Fatal Internal Compiler Error: %s\n", message);
	exit(1);
}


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
	 * Sanity check before we allow this
	 */
	if(value == NULL){
		trigger_ice_panic("Attempt to insert a NULL value into a hashset");
	}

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
 * Determine whether or not the given hash set contains the given key or not
 */
u_int8_t hash_set_contains_key(hash_set_t* hash_set, void* key){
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
			return TRUE;
		}

		current = current->next;
	}

	/**
	 * If we got here then we've found nothing at all
	 */
	return FALSE;
}


/**
 * A generic string hash that callers can default to. Uses the 
 * FNV-1a 64 bit hash
 *
 * FNV-1a 64 bit hash:
 * 	hash <- FNV_prime
 *
 * 	for each hashable value:
 * 		hash ^= value
 * 		hash *= FNV_PRIME
 * 		
 * 	key % keyspace
 *
 * 	return key
 */
u_int64_t hash_string_FNV_1a64(char* string, int32_t keyspace){
	//The hash we have
	u_int64_t hash = OFFSET_BASIS;

	/**
	 * Run through the entire string
	 */
	char* cursor = string;
	for(; *cursor != '\0'; cursor++){
		hash ^= *cursor;
		hash *= FNV_PRIME;
	}

	//We will perform avalanching here by shifting, multiplying and shifting. The shifting
	//itself ensures that the higher order bits effect all of the lower order ones
	hash ^= hash >> 33;
	hash *= FINALIZER_CONSTANT_1;
	hash ^= hash >> 33;
	hash *= FINALIZER_CONSTANT_2;
	hash ^= hash >> 33;

	//Cut it down to our keyspace
	return hash & (keyspace - 1);
}


/**
 * A generic pointer hash that callers can default to. Uses the 
 * FNV-1a 64 bit hash
 *
 * 	hash <- FNV_prime
 *
 * 	for each hashable value:
 * 		hash ^= value
 * 		hash *= FNV_PRIME
 * 		
 * 	key % keyspace
 *
 * 	return key
 */
u_int64_t hash_pointer_FNV_1a64(void* pointer, int32_t keyspace){
	/**
	 * Get a starting hash and cast the pointer to be 64 bits
	 */
	u_int64_t hash = OFFSET_BASIS;
	u_int64_t casted_pointer = (u_int64_t)pointer;
	
	/**
	 * Hash the pointer byte-by-byte
	 */
	for(int32_t i = 0; i < 8; i++){
		hash ^= (u_int8_t)casted_pointer;
		hash *= FNV_PRIME;

		casted_pointer >>= 8;
	}

	//We will perform avalanching here by shifting, multiplying and shifting. The shifting
	//itself ensures that the higher order bits effect all of the lower order ones
	hash ^= hash >> 33;
	hash *= FINALIZER_CONSTANT_1;
	hash ^= hash >> 33;
	hash *= FINALIZER_CONSTANT_2;
	hash ^= hash >> 33;

	//Cut it down to our keyspace
	return hash & (keyspace - 1);
}


/**
 * Free all memory related to the hash set
 */
void hash_set_dealloc(hash_set_t* hash_set){
	free(hash_set->hash_set);
	*hash_set = (hash_set_t)INITIALIZE_BLANK_HASH_SET;
}
