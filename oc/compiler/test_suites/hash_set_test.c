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
#include "../utils/hash_set/hash_set.h"
#include <assert.h>


int main() {
	/**
	 * Allocate the hash set using the generic pointer hash, keyspace of 100
	 */
	int32_t keyspace = 100;
	hash_set_t hash_set = hash_set_alloc(hash_pointer_FNV_1a64, 100);

	/**
	 * Create the type symtab and get an i32 type
	 */
	type_symtab_t* type_symtab = type_symtab_alloc();
	add_all_basic_types(type_symtab);
	generic_type_t* i32_type = lookup_type_name_only(type_symtab, "i32", NOT_MUTABLE)->type;

	/**
	 * Let's use 6 basic blocks to play around with
	 */
	basic_block_t* block1 = basic_block_alloc(NULL, NULL, FALSE);
	basic_block_t* block2 = basic_block_alloc(NULL, NULL, FALSE);
	basic_block_t* block3 = basic_block_alloc(NULL, NULL, FALSE);
	basic_block_t* block4 = basic_block_alloc(NULL, NULL, FALSE);
	basic_block_t* block5 = basic_block_alloc(NULL, NULL, FALSE);
	basic_block_t* block6 = basic_block_alloc(NULL, NULL, FALSE);

	/**
	 * And then we'll also need to use 6 variables
	 */
	three_addr_var_t* var1 = emit_temp_var(jk)





	/**
	 * Cleanup when done and return success
	 */
	basic_block_dealloc(block1);
	basic_block_dealloc(block2);
	basic_block_dealloc(block3);
	basic_block_dealloc(block4);
	basic_block_dealloc(block5);
	basic_block_dealloc(block6);
	hash_set_dealloc(&hash_set);
	type_symtab_dealloc(type_symtab);
	return 0;
}
