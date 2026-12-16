/**
 * A header file for the type system of Ollie lang. This type system handles both type definition
 * and type inference, as well as type checking for the parsing stage of the compilation
 *
 * Complex Type Equivalence Philosophy: Name equivalence only. Two complex types are equivalent iff they have the same name
*/
//Include guards
#ifndef TYPE_SYSTEM_H
#define TYPE_SYSTEM_H

#include "../lexer/lexer.h"
#include "../utils/dynamic_array/dynamic_array.h"
#include "../utils/visibility.h"
#include <stdint.h>
#include <sys/types.h>

#define MAX_FUNCTION_TYPE_PARAMS 6

//The generic global type type
typedef struct generic_type_t generic_type_t;
//A function type
typedef struct function_type_t function_type_t;

//A type for which side we're on
typedef enum{
	SIDE_TYPE_LEFT,
	SIDE_TYPE_RIGHT,
} side_type_t;

/**
 * What kind of memory layout do we have? For values
 * like true multidimensional arrays, we have a contiguous
 * memory layout. For values that are arrays of pointers,
 * the memory layout is in fact not contiguous at all
 */
typedef enum {
	MEMORY_LAYOUT_TYPE_CONTIGUOUS,
	MEMORY_LAYOUT_TYPE_NON_CONTIGUOUS,
} memory_layout_type_t;

/**
 * Is a type mutable or not
 */
typedef enum {
	NOT_MUTABLE = 0,
	MUTABLE
} mutability_type_t;

/**
 * What kind of word length do we have -- used for instructions
 */
typedef enum{
	BYTE,
	WORD,
	DOUBLE_WORD,
	QUAD_WORD,
	DOUBLE_QUAD_WORD, //Double quad word for memory copying
	SINGLE_PRECISION, //F32
	DOUBLE_PRECISION, //F64
} variable_size_t;


/**
 * Which class of type is it?
 */
typedef enum type_class_t {
	TYPE_CLASS_BASIC,
	TYPE_CLASS_ARRAY,
	TYPE_CLASS_STRUCT,
	TYPE_CLASS_ENUMERATED,
	TYPE_CLASS_POINTER,
	TYPE_CLASS_FUNCTION_SIGNATURE, /* Function pointer type */
	TYPE_CLASS_UNION, /* For discriminating union types */
	TYPE_CLASS_ALIAS, /* Alias types */
	TYPE_CLASS_ERROR, /* Specialized error types */
	TYPE_CLASS_ELABORATIVE /* Specialized elaborative param type */
} type_class_t;

//========================= Utility Macros ============================
/**
 * Determine whether a type is or is not a void type
 */
#define IS_VOID_TYPE(type) \
	((type->type_class == TYPE_CLASS_BASIC && type->basic_type_token == VOID) ? TRUE : FALSE)

/**
 * Determine whether a type is or is not floating point
 */
#define IS_FLOATING_POINT(type)\
	((type->type_class == TYPE_CLASS_BASIC && ((type->basic_type_token == F32) || (type->basic_type_token == F64) || (type->basic_type_token == F128))) ? TRUE : FALSE)
//========================= Utility Macros ============================


/**
 * A lot of times we need optionality in a type system. The generic type provides this.
 * For example, in an array, we want the option to have an array of structures, an array of
 * pointers, etc. This generic type allows the array to hold one generic and take action based
 * on what it's holding, as opposed to having several different classes of arrays
 */
struct generic_type_t{
	//The name of the type
	dynamic_string_t type_name;
	/**
	 * All fields in this union are
	 * mutually exclusive with one another.
	 * To save space, we'll bundle them all in a union
	 * and then access whichever is needed based on the type 
	 * class
	 */
	union {
		//The id for an error type. This is guaranteed to be unique per-error
		u_int32_t error_type_id;
		//What is the member type of an array
		generic_type_t* member_type;
		//What does a pointer type point to?
		generic_type_t* points_to;
		//For function pointers
		function_type_t* function_type;
		//Store all values in a struct
		dynamic_array_t struct_table;
		//The union table
		dynamic_array_t union_table;
		//The enumeration table stores all values in an enum
		dynamic_array_t enumeration_table;
		//The aliased type
		generic_type_t* aliased_type;
		//The type that we elaborate(for an elaborative param)
		generic_type_t* elaborates;
	} internal_types;

	/**
	 * Some types like array types also store their
	 * number of members. Types like pointer
	 * types store flags that represent whether or not
	 * they are a void pointer. We'll have this
	 * "internal values" field to store these mutually
	 * exclusive fields in an efficient way
	 */
	union {
		/**
		 * For elaborative parameters *THAT ARE ARRAYS*, we actually
		 * pass the arrays as pointers. Ollie does not do pass-by-copy
		 * with arrays. To avoid repeatedly converting between arrays and
		 * pointers, we will instead store the equivalent pointer
		 * type here
		 */
		generic_type_t* elaborated_array_pointer_equivalent;
		//What is the integer type that an enum uses?
		generic_type_t* enum_integer_type;
		//The largest member type in a struct/union
		generic_type_t* largest_member_type;
		//The number of members in an array
		u_int32_t num_members;
		//Is a type a void pointer?
		u_int8_t is_void_pointer;
	} internal_values;

	//When was it defined: -1 = generic type
	int32_t line_number;
	//These 2 are used for enum types, quickly accessing min and max values
	int32_t max_enum_value;
	int32_t min_enum_value;
	//All generic types have a size
	u_int32_t type_size;
	//Has this type been fully defined or not? This will be used to avoid 
	//struct/union member recursive definitions with incomplete types
	u_int8_t type_complete;
	/**
	 * Is this a mutable type? We need to take this into account whenever doing
	 * any kind of operation checking. Mutable versions of the same type are stored
	 * as separate records
	 */
	mutability_type_t mutability;
	/**
	 * What is the memory profile of this type? Is it contiguous or is it non-contiguous? This
	 * is only going to be applicable for pointers/arrays
	 */
	memory_layout_type_t memory_layout_type;
	//Basic types don't need anything crazy - just a token that stores what they are
	ollie_token_t basic_type_token;
	//What class of type is it
	type_class_t type_class;
	//Is this an anonymous type? Anonymous types have *no* name
	u_int8_t is_anonymous;
	//Is this a contiguous enum type? Contiguous enum types are enums where each value is 1 apart
	u_int8_t is_contiguous_enum;
};


/**
 * A function type is a function signature that is used for function pointers
 * For a function type, we simply need a list of parameters and a return type
 */
struct function_type_t{
	//A list of parameters which are just types - since we encode everything
	//that we need to into the type system
	dynamic_array_t function_parameters;
	//What errors does this function raise potentially?
	dynamic_array_t potential_errors;
	//The return type
	generic_type_t* return_type;
	//General purpose count
	u_int32_t general_purpose_param_count;
	//SSE param count
	u_int32_t SSE_param_count;
	//The pass by copy param count
	u_int32_t pass_by_copy_param_count;
	//Does this return a void type?
	u_int8_t returns_void;
	//Does this function return by copy? This is true for structs and union return types
	u_int8_t returns_by_copy;
	//What is the visibility level of the given function
	visibilty_type_t visibility;
	//Is this function inlined:
	u_int8_t is_inlined;
	//Does this contain stack params?
	u_int8_t contains_stack_params;
	//Does this contain an elaborative stack param
	u_int8_t contains_elaborative_stack_param;
	//Is it possible for this function to raise an error?
	u_int8_t raises_errors;
};


/**
 * Does this type represent a memory region and not
 * a single variable?
 */
u_int8_t is_memory_region(generic_type_t* type);

/**
 * Does this type represent a memory address?
 */
u_int8_t is_memory_address_type(generic_type_t* type);

/**
 * Get the type that we need to align for. On structs, it's the largest
 * primitive member and on arrays, it's the member size
 */
generic_type_t* get_base_alignment_type(generic_type_t* type);

/**
 * Get the base alignment size for an elaborative param. This has special rules around
 * structs/unions for memory copying and for arrays
 */
int64_t get_alignment_size_for_elaborative_param(generic_type_t* type_being_elaborated);

/**
 * Get the alignment that will be used in the .data section for
 * a global variable. For basic types, their type size is simply used.
 * For all non_basic types, their alignment is rounded down to the nearest
 * whole power of 2(for example, 48 would become 32 aligned, etc.)
 */
u_int32_t get_data_section_alignment(generic_type_t* type);

/**
 * Is the given type memory movement appropriate
 */
u_int8_t is_type_address_calculation_compatible(generic_type_t* type);

/**
 * Is this type valid for memory addressing?
 */
u_int8_t is_type_valid_for_memory_addressing(generic_type_t* type);

/**
 * Is the type valid to be used in a conditional?
 */
u_int8_t is_type_valid_for_conditional(generic_type_t* type);

/**
 * Do we need a converting move to convert between two types?
 */
u_int8_t is_converting_move_required(generic_type_t* destination_type, generic_type_t* source_type);

/**
 * Determine the compatability for two types inside of a ternary expression. This presents a unqiue case
 * because a ternary type is, in a way, both an assignment and an operation rolled together. There are also
 * unqiue mutability constraints with ternary compatibility that will be explored here
 */
generic_type_t* determine_ternary_compatibility(void* symtab, generic_type_t** a, generic_type_t** b);

/**
 * Determine the compatibility of two types and coerce appropraitely. The double pointer
 * reference exists so that this method may transform types as appropriate
 */
generic_type_t* determine_compatability_and_coerce(void* type_symtab, generic_type_t** a, generic_type_t** b, ollie_token_t op);

/**
 * Are we able to assign something of "source_type" to something on "destination_type"? Returns
 * NULL if we can't
 */
generic_type_t* types_assignable(generic_type_t* destination_type, generic_type_t* source_type);

/**
 * Are we able to assign a constant of "source_type" to something on "destination_type"? Returns
 * NULL if we can't. Constants have unique rules around truncation which is why we do this
 */
generic_type_t* types_assignable_constant(generic_type_t* destination_type, generic_type_t* constant_source_type);

/**
 * Are two function signatures literally 100% identical? This is mainly used for assignability 
 * and helping with overloads. There is another rule that will determine if they are equivalent
 * enough to be considered the same, but this is the strictest rule
 */
u_int8_t function_signatures_identical(generic_type_t* a, generic_type_t* b);

/**
 * Are function signatures equivalent? This is used when we may not have
 * an exact match but a close enough match will do just fine for us. Equivalent
 * functions can differ in there visibility(public/private) and inlined status.
 * Everything else must be the exact same
 */
u_int8_t function_signatures_equivalent(generic_type_t* a, generic_type_t* b);

/**
 * Are these two functions different enough to actually overload? Remember that in order to actually
 * overload a function, we need to have *at least one parameter in one spot be of a different type*
 *
 * No other differences will be considered. Return type and error raising *DO NOT COUNT*
 */
u_int8_t do_function_signatures_differ_enough_to_overload(generic_type_t* a, generic_type_t* b);

/**
 * Are two types *exactly* equal or not? This will account for type aliasing as well
 *
 * NOTE: this will also factor in mutability differences, which is not desirable for a lot of
 * our use cases
 */
u_int8_t types_identical(generic_type_t* a, generic_type_t* b);

/**
 * Are two types basically equivalent for function overloading? This is a middle
 * ground between types_identical, which is very strict, and types_assignable, which
 * is very lenient. Only basic types are going to be allowed to differ, but for example,
 * an i8 in an i32 slot is going to be considered equivalent
 */
u_int8_t types_overloading_equivalent(generic_type_t* destination, generic_type_t* source);

/**
 * Dynamically allocate and create a basic type
*/
generic_type_t* create_basic_type(char* type_name, ollie_token_t basic_type, mutability_type_t mutability);

/**
 * Create the size type with a given mutability. We'd only ever expect
 * to call this on startup
 *
 * NOTE: we should have an underlying U32 with the exact same mutability 
 * as the given mutability
 */
generic_type_t* create_size_type(generic_type_t* underlying_u32, mutability_type_t mutability);

/**
 * Dynamically allocate and create an error type
 */
generic_type_t* create_error_type(char* type_name, u_int32_t line_number);

/**
 * Dynamically allocate and create an elaborative stack param type
 */
generic_type_t* create_elaborative_type(generic_type_t* elaborates, u_int32_t line_number);

/**
 * Strip any aliasing away from a type that we have
 */
generic_type_t* dealias_type(generic_type_t* type);

/**
 * Dynamically allocate and create a pointer type
 */
generic_type_t* create_pointer_type(generic_type_t* points_to, u_int32_t line_number, mutability_type_t mutability);

/**
 * Dynamically allocate and create an enumerated type
 */
generic_type_t* create_enumerated_type(dynamic_string_t type_name, u_int32_t line_number, mutability_type_t mutability);

/**
 * Dynamically allocate and create an anonymous struct type
 */
generic_type_t* create_anonymous_struct_type(u_int32_t line_number, mutability_type_t mutability);

/**
 * Dynamically allocate and create a struct type
 *
 * Note: This only generates the immutable version of the struct. The mutable version
 * comes afterwards
 */
generic_type_t* create_struct_type(dynamic_string_t type_name, u_int32_t line_number, mutability_type_t mutability);

/**
 * Dynamically allocate and create a union type
 */
generic_type_t* create_union_type(dynamic_string_t type_name, u_int32_t line_number, mutability_type_t mutability);

/**
 * Dynamically allocate and create an anonymous union type
 */
generic_type_t* create_anonymous_union_type(u_int32_t line_number, mutability_type_t mutability);

/**
 * Get the type that a given function's elaborative parameter "elaborates"
 * If someone mistakenly calls this with a function that doesn't have
 * an elaborative param we return NULL
 */
generic_type_t* get_elaborated_type(function_type_t* signature);

/**
 * Is the given binary operation valid for the type that was specificed?
 */
u_int8_t is_binary_operation_valid_for_type(generic_type_t* type, ollie_token_t binary_op, side_type_t side);

/**
 * Is the given unary operation valid for the type that was specificed?
 */
u_int8_t is_unary_operation_valid_for_type(generic_type_t* type, ollie_token_t unary_op);

/**
 * Is the given unary operation valid for the type that was specificed?
 */
u_int8_t is_unary_operation_valid_for_type(generic_type_t* type, ollie_token_t unary_op);

/**
 * Add a value into a construct's table
 */
void add_struct_member(generic_type_t* type, void* member_var);

/**
 * Finalize the alignment of the struct. This finalization step guarantees
 * that the struct ends up with an address that is at least a multiple of 2
 */
void finalize_struct_alignment(generic_type_t* type);

/**
 * Add a value to an enumeration's list of values
 */
u_int8_t add_enum_member(generic_type_t* enum_type, void* enum_member, u_int8_t user_defined_values);

/**
 * Add a value into the union's list of members
 */
u_int8_t add_union_member(generic_type_t* union_type, void* member_var);

/**
 * Finalize the alignment of the union. This finalization step guarantees
 * that the union ends up with an address that is at least a multiple of 2
 */
void finalize_union_alignment(generic_type_t* type);

/**
 * Print the full name of a type *into* the char buffer that
 * is provided
 */
void print_full_type_name(generic_type_t* type, char* name);

/**
 * Does this struct contain said member? Return the variable if yes, NULL if not
 */
void* get_struct_member(generic_type_t* structure, char* name);

/**
 * Get the struct member at a given index. If the index is out of bounds
 * then we will return NULL
 */
void* get_struct_member_at_index(generic_type_t* structure, int32_t index);

/**
 * Does this union contain said member? Return the variable if yes, NULL if not
 */
void* get_union_member(generic_type_t* union_type, char* name);

/**
 * Get the referenced type regardless of how many indirection levels there are
 */
generic_type_t* get_referenced_type(generic_type_t* starting_type, u_int16_t indirection_level);

/**
 * Dynamically allocate and create an array type
 */
generic_type_t* create_array_type(generic_type_t* points_to, u_int32_t line_number, u_int32_t num_members, mutability_type_t mutability);

/**
 * If we are inserting bounds into an array type, then we know that the
 * array type previously had no bounds at all 
 */
void insert_bounds_for_array(generic_type_t* array_type);

/**
 * Take in an array type and convert it to an equivalent pointer. The mutability will
 * remain unchanged. This is meant to represent the array's decay into a pointer
 */
generic_type_t* convert_array_type_to_equivalent_pointer(generic_type_t* array_type);

/**
 * Dynamically allocate and create an aliased type
 */
generic_type_t* create_aliased_type(char* type_name, generic_type_t* aliased_type, u_int32_t line_number, mutability_type_t mutability);

/**
 * Dynamically allocate and create a function pointer type
 */
generic_type_t* create_function_pointer_type(visibilty_type_t visibility, u_int8_t is_inlined, u_int32_t line_number, u_int8_t raises_errors, mutability_type_t mutability);

/**
 * Handle all of the bookkeeping needed when adding a return value to a function type. This includes
 * the is_void_type flag, as well as anything that needs to happen if we are returning a stack
 * passed return value
 */
void add_return_type_to_signature(generic_type_t* function_signature, generic_type_t* return_type);

/**
 * Compute the operand type for a logical and/or operation
 */
generic_type_t* get_operand_type_for_logical_operation(void* symtab, generic_type_t* type_a, generic_type_t* type_b);

/**
 * Compute the operand type for a relational operation. We perform floating point
 * coercion here. j
 */
generic_type_t* get_operand_type_for_relational_operation(void* symtab, generic_type_t* type_a, generic_type_t* type_b);

/**
 * Add a function's parameter in
 */
void add_parameter_to_function_type(generic_type_t* function_type, generic_type_t* parameter);

/**
 * Print a function pointer type out
 */
void generate_function_pointer_type_name(generic_type_t* function_pointer_type);

/**
 * Generate a failure message for when the "types_assignable" call fails
 */
void generate_types_assignable_failure_message(char* info, generic_type_t* source_type, generic_type_t* destination_type);

/**
 * Perform a symbolic dereference of a type
 */
generic_type_t* dereference_type(generic_type_t* pointer_type);

/**
 * Select the size based only on a type
 */
variable_size_t get_type_size(generic_type_t* type);

/**
 * Determine if a type is an integer or not
 */
u_int8_t is_integer_type(generic_type_t* type);

/**
 * Is a type signed?
 */
u_int8_t is_type_signed(generic_type_t* type);

/**
 * Is this type equivalent to a char**? This is used
 * exclusively for main function validation
 */
u_int8_t is_type_string_array(generic_type_t* type);

/**
 * Destroy a type that is no longer in use
*/
void type_dealloc(generic_type_t* type);

/**
 * Is the given type conditional move compatible? Remember that we only
 * can do conditional moves for basic non-float types or pointer types
 */
static inline u_int8_t is_type_conditional_move_compatible(generic_type_t* type){
	switch(type->type_class){
		case TYPE_CLASS_BASIC: {
			if(type->basic_type_token == VOID || type->basic_type_token == F32 || type->basic_type_token == F64){
				return FALSE;
			}

			return TRUE;
		}

		case TYPE_CLASS_POINTER: {
			return TRUE;
		}

		default: {
			return FALSE;
		}
	}
}


/**
 * Is the given type eligible to be switched on in a switch statement?
 */
static inline u_int8_t is_type_eligible_for_switch_statement(generic_type_t* type){
	switch(type->type_class){
		case TYPE_CLASS_BASIC:
			//Only things that don't count are voids and floats
			switch(type->basic_type_token){
				case VOID:
				case F32:
				case F64:
					return FALSE;
				default:
					return TRUE;
			}

		//All enumerated types are valid
		case TYPE_CLASS_ENUMERATED:
			return TRUE;

		//Anything else is an immediate no
		default:
			return FALSE;
	}
}


/**
 * Is a given type "exhaustive switch eligible"?
 *
 * Remember that exhaustive switch statements do not require
 * the user to enter a default clause. This will only ever
 * work if we are confident that all possible values are
 * accounted for within the switching on type's range
 *
 * Only enum types who have less than the MAX_SWITCH_RANGE members will
 * even be considered. Even then, there will need to be *0* gaps
 * in between the values for this to work
 */
static inline u_int8_t is_type_exhaustive_switch_eligible(generic_type_t* type){
	//Make sure it's not aliased
	type = dealias_type(type);

	//If it's not an enum type then this isn't going to work
	if(type->type_class != TYPE_CLASS_ENUMERATED){
		return FALSE;
	}
	
	//If the enum type is contiguous, then we do have an exhaustive switch eligible type
	return type->is_contiguous_enum == TRUE ? TRUE: FALSE;
}
#endif /* TYPE_SYSTEM_H */
