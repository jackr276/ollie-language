/**
 * Simple testing suite for symtab
*/

//Link to the symtab
#include "../symtab/symtab.h"
#include <assert.h>
#include <stdio.h>
#include <sys/types.h>

/**
 * Run through and test the variable subsystem first
 */
static void test_variables(){
	u_int16_t num_collisions = 0;

	//Level one identifiers
	char* idents_l1[] = {"x", "y", "main", "my_func", "fibonacci"};
	//Level two(inner scope) identifiers
	char* idents_l2[] = {"x", "y"};

	//Initialize the global symtab
	variable_symtab_t* symtab = variable_symtab_alloc();

	//We always initialize the scope
	initialize_variable_scope(symtab, NULL, NULL);

	for(u_int8_t i = 0; i < 5; i++){
		dynamic_string_t string = dynamic_string_alloc();
		dynamic_string_set(&string, idents_l1[i]);

		num_collisions += insert_variable(symtab, create_variable_record(&string, NULL, NULL, 0, 0));
	}

	printf("Collisions: %d\n", num_collisions);
	
	//make a new scope
	initialize_variable_scope(symtab, NULL, NULL);
	symtab_variable_record_t* found;

	for(u_int8_t i = 0; i < 2; i++){
		dynamic_string_t string = dynamic_string_alloc();
		dynamic_string_set(&string, idents_l2[i]);

		num_collisions += insert_variable(symtab, create_variable_record(&string, NULL, NULL, 0, 0));
	}


	for(u_int8_t i = 0; i < 2; i++){
		found = lookup_variable(symtab, idents_l2[i]); 
		print_variable_record(found);
	}

	found = lookup_variable(symtab, "my_func"); 
	print_variable_record(found);

	finalize_variable_scope(symtab);

	for(u_int8_t i = 0; i < 2; i++){
		found = lookup_variable(symtab, idents_l2[i]); 
		print_variable_record(found);
	}
	
	found = lookup_variable(symtab, "my_func"); 
	print_variable_record(found);

	//Destroy it with the top reference
	variable_symtab_dealloc(symtab);
}


/**
 * Test our ability to handle types and type lookups
 * This is especially important for mutable and immutable types
 */
static void test_types(){
	//Initialize our type symtab
	type_symtab_t* type_symtab = type_symtab_alloc();

	//Initialize the given type scope
	initialize_type_scope(type_symtab);

	//Add all immutable and non-immutable version of our basic type
	//into the type system
	u_int16_t basic_type_collision_count = add_all_basic_types(type_symtab);

	//Print it out
	printf("Collisions for basic types: %d\n", basic_type_collision_count);
	assert(basic_type_collision_count <= 3);

	//Let's try retrieving all of these now - both mutable and immutable versions
	//Immutable versions
	symtab_type_record_t* immutable_char = lookup_type_name_only(type_symtab, "char", NOT_MUTABLE);
	assert(immutable_char != NULL);

	symtab_type_record_t* immutable_u8 = lookup_type_name_only(type_symtab, "u8", NOT_MUTABLE);
	assert(immutable_u8 != NULL);

	symtab_type_record_t* immutable_i8 = lookup_type_name_only(type_symtab, "i8", NOT_MUTABLE);
	assert(immutable_i8 != NULL);

	symtab_type_record_t* immutable_u16 = lookup_type_name_only(type_symtab, "u16", NOT_MUTABLE);
	assert(immutable_u16 != NULL);

	symtab_type_record_t* immutable_i16 = lookup_type_name_only(type_symtab, "i16", NOT_MUTABLE);
	assert(immutable_i16 != NULL);

	symtab_type_record_t* immutable_u32 = lookup_type_name_only(type_symtab, "u32", NOT_MUTABLE);
	assert(immutable_u32 != NULL);

	symtab_type_record_t* immutable_i32 = lookup_type_name_only(type_symtab, "i32", NOT_MUTABLE);
	assert(immutable_i32 != NULL);

	symtab_type_record_t* immutable_u64 = lookup_type_name_only(type_symtab, "u64", NOT_MUTABLE);
	assert(immutable_u64 != NULL);

	symtab_type_record_t* immutable_i64 = lookup_type_name_only(type_symtab, "i64", NOT_MUTABLE);
	assert(immutable_i64 != NULL);

	symtab_type_record_t* immutable_size = lookup_type_name_only(type_symtab, "size", NOT_MUTABLE);
	assert(immutable_size != NULL);

	//Now get all of our mutable versions
	symtab_type_record_t* mutable_char = lookup_type_name_only(type_symtab, "char", MUTABLE);
	assert(mutable_char != NULL);

	symtab_type_record_t* mutable_u8 = lookup_type_name_only(type_symtab, "u8", MUTABLE);
	assert(mutable_u8 != NULL);

	symtab_type_record_t* mutable_i8 = lookup_type_name_only(type_symtab, "i8", MUTABLE);
	assert(mutable_i8 != NULL);

	symtab_type_record_t* mutable_u16 = lookup_type_name_only(type_symtab, "u16", MUTABLE);
	assert(mutable_u16 != NULL);

	symtab_type_record_t* mutable_i16 = lookup_type_name_only(type_symtab, "i16", MUTABLE);
	assert(mutable_i16 != NULL);

	symtab_type_record_t* mutable_u32 = lookup_type_name_only(type_symtab, "u32", MUTABLE);
	assert(mutable_u32 != NULL);

	symtab_type_record_t* mutable_i32 = lookup_type_name_only(type_symtab, "i32", MUTABLE);
	assert(mutable_i32 != NULL);

	symtab_type_record_t* mutable_u64 = lookup_type_name_only(type_symtab, "u64", MUTABLE);
	assert(mutable_u64 != NULL);

	symtab_type_record_t* mutable_i64 = lookup_type_name_only(type_symtab, "i64", MUTABLE);
	assert(mutable_i64 != NULL);

	symtab_type_record_t* generic_error_type = lookup_type_name_only(type_symtab, "error", NOT_MUTABLE);
	assert(generic_error_type != NULL);

	symtab_type_record_t* mutable_size = lookup_type_name_only(type_symtab, "size", MUTABLE);
	assert(mutable_size != NULL);

	//These all need to be *distinct*, so assert that they are not equal
	assert(mutable_i8 != immutable_i8);
	assert(mutable_u8 != immutable_u8);
	assert(mutable_i16 != immutable_i16);
	assert(mutable_u16 != immutable_u16);
	assert(mutable_i32 != immutable_i32);
	assert(mutable_u32 != immutable_u32);
	assert(mutable_i64 != immutable_i64);
	assert(mutable_u64 != immutable_u64);
	assert(mutable_char != immutable_char);
	assert(mutable_size != immutable_size);

	//Grab these more complex ones while we're at it
	symtab_type_record_t* mutable_char_ptr = lookup_type_name_only(type_symtab, "char*", MUTABLE);
	assert(mutable_char_ptr != NULL);

	symtab_type_record_t* immutable_char_ptr = lookup_type_name_only(type_symtab, "char*", NOT_MUTABLE);
	assert(immutable_char_ptr != NULL);

	/**
	 * Create the first of several array types
	 */
	u_int32_t array_collision_count = 0;

	generic_type_t* array_type1 = create_array_type(mutable_i32->type, 0, 15, MUTABLE);
	symtab_type_record_t* array_type_symtab1 = create_type_record(array_type1);
	array_collision_count += insert_type(type_symtab, array_type_symtab1);

	generic_type_t* array_type2 = create_array_type(mutable_i32->type, 0, 15, NOT_MUTABLE);
	symtab_type_record_t* array_type_symtab2 = create_type_record(array_type2);
	array_collision_count += insert_type(type_symtab, array_type_symtab2);

	generic_type_t* array_type3 = create_array_type(mutable_i32->type, 0, 32, MUTABLE);
	symtab_type_record_t* array_type_symtab3 = create_type_record(array_type3);
	array_collision_count += insert_type(type_symtab, array_type_symtab3);

	generic_type_t* array_type4 = create_array_type(mutable_i32->type, 0, 32, NOT_MUTABLE);
	symtab_type_record_t* array_type_symtab4 = create_type_record(array_type4);
	array_collision_count += insert_type(type_symtab, array_type_symtab4);

	/**
	 * Verify that we can disambiguate these values
	 */
	symtab_type_record_t* found_array3 = lookup_type(type_symtab, array_type3);
	assert(found_array3 != NULL);
	symtab_type_record_t* found_array4 = lookup_type(type_symtab, array_type4);
	assert(found_array4 != NULL);
	assert(found_array3 != found_array4);

	/**
	 * Verify that these are an exact match
	 */
	assert(found_array3 == array_type_symtab3);
	assert(found_array4 == array_type_symtab4);

	printf("Array collisions are %d\n", array_collision_count);
	assert(array_collision_count == 0);

	//Finalize the type scope
	finalize_type_scope(type_symtab);

	//Deinitialize it down here
	type_symtab_dealloc(type_symtab);
}


/**
 * Just run through some simple tests
*/
int main(){
	//Run the variable test first
	test_variables();

	//Now test our type system
	test_types();
}
