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
	hash_set_t hash_set = hash_set_alloc(hash_pointer_FNV_1a64, keyspace);

	/**
	 * We'll need a dummy function to have for block allocation
	 */
	dynamic_string_t dummy_fn = dynamic_string_alloc();
	dynamic_string_set(&dummy_fn, "dummy");
	symtab_function_record_t* function_record = create_function_record(&dummy_fn, NULL, VISIBILITY_TYPE_PUBLIC, 0, 0);

	/**
	 * Create the type symtab and get an i32 type
	 */
	type_symtab_t* type_symtab = type_symtab_alloc();
	initialize_type_scope(type_symtab);
	add_all_basic_types(type_symtab);
	generic_type_t* i32_type = lookup_type_name_only(type_symtab, "i32", NOT_MUTABLE)->type;

	/**
	 * Let's use 6 basic blocks to play around with
	 */
	basic_block_t* block1 = basic_block_alloc(function_record, NULL, FALSE);
	basic_block_t* block2 = basic_block_alloc(function_record, NULL, FALSE);
	basic_block_t* block3 = basic_block_alloc(function_record, NULL, FALSE);
	basic_block_t* block4 = basic_block_alloc(function_record, NULL, FALSE);
	basic_block_t* block5 = basic_block_alloc(function_record, NULL, FALSE);
	basic_block_t* block6 = basic_block_alloc(function_record, NULL, FALSE);

	/**
	 * Block 7 intentionally will not have anything mapped to it
	 */
	basic_block_t* block7 = basic_block_alloc(function_record, NULL, FALSE);

	/**
	 * And then we'll also need to use 6 variables
	 */
	three_addr_var_t* var1 = emit_temp_var(i32_type);
	three_addr_var_t* var2 = emit_temp_var(i32_type);
	three_addr_var_t* var3 = emit_temp_var(i32_type);
	three_addr_var_t* var4 = emit_temp_var(i32_type);
	three_addr_var_t* var5 = emit_temp_var(i32_type);
	three_addr_var_t* var6 = emit_temp_var(i32_type);

	/**
	 * Insert our block/variable relationship here and keep
	 * track of what the counts are
	 */
	int32_t collision_count = 0;
	collision_count += hash_set_insert(&hash_set, block1, var1);
	collision_count += hash_set_insert(&hash_set, block2, var2);
	collision_count += hash_set_insert(&hash_set, block3, var3);
	collision_count += hash_set_insert(&hash_set, block4, var4);
	collision_count += hash_set_insert(&hash_set, block5, var5);
	collision_count += hash_set_insert(&hash_set, block6, var6);

	/**
	 * Display the collision rate. We cannot assert on this because
	 * it will be different every time - we can never guarantee what
	 * memory addresses we are assigned
	 */
	printf("COLLISION COUNT IS %d\n", collision_count);
	printf("COLLISIION RATE %.4f\n", (double)collision_count / 6);

	/**
	 * Ensure that we are *NOT* able to find block 7
	 */
	three_addr_var_t* found_var7 = hash_set_get(&hash_set, block7);
	assert(found_var7 == NULL);

	/**
	 * Look up everything now. We should be able to find these all
	 * no problem
	 */
	three_addr_var_t* found_var1 = hash_set_get(&hash_set, block1);
	three_addr_var_t* found_var2 = hash_set_get(&hash_set, block2);
	three_addr_var_t* found_var3 = hash_set_get(&hash_set, block3);
	three_addr_var_t* found_var4 = hash_set_get(&hash_set, block4);
	three_addr_var_t* found_var5 = hash_set_get(&hash_set, block5);
	three_addr_var_t* found_var6 = hash_set_get(&hash_set, block6);

	/**
	 * For each variable, assert that we can find it and that we 
	 * are able to match it with what we put in
	 */
	assert(found_var1 != NULL);
	assert(found_var1 == var1);

	assert(found_var2 != NULL);
	assert(found_var2 == var2);

	assert(found_var3 != NULL);
	assert(found_var3 == var3);

	assert(found_var4 != NULL);
	assert(found_var4 == var4);

	assert(found_var5 != NULL);
	assert(found_var5 == var5);

	assert(found_var6 != NULL);
	assert(found_var6 == var6);

	/**
	 * Cleanup when done and return success
	 */
	basic_block_dealloc(block1);
	basic_block_dealloc(block2);
	basic_block_dealloc(block3);
	basic_block_dealloc(block4);
	basic_block_dealloc(block5);
	basic_block_dealloc(block6);
	basic_block_dealloc(block7);
	hash_set_dealloc(&hash_set);
	type_symtab_dealloc(type_symtab);
	return 0;
}
