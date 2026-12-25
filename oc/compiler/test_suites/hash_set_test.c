/**
 * Author: Jack Robbins
 * This test goes over the hash_set module in Ollie, specifically for edge sets and
 * basic blocks
 */

/**
 * We'll be simulating an edge to variable mapping
 */
#include "../utils/three_address_variable.h"
#include "../utils/basic_block/basic_block.h"
#include "../cfg/cfg.h"
#include "../utils/hash_set/hash_set.h"
#include <assert.h>


int main() {
	/**
	 * Allocate the hash set using the generic pointer hash, keyspace of 100
	 */
	int32_t keyspace = 100;
	hash_set_t hash_set = hash_set_alloc(hash_pointer_FNV_1a64, 100);

	/**
	 * Cleanup when done and return success
	 */
	hash_set_dealloc(&hash_set);
	return 0;
}
