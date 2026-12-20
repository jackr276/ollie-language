/**
 * Author: Jack Robbins
 *
 * The abstract syntax tree is what will be generated through the very first run of the compiler.
*/

#ifndef AST_H
#define AST_H

//Need the lexer and the types here
#include "../lexer/lexer.h"
#include "../type_system/type_system.h"
#include "../symtab/symtab.h"
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/**
 * All nodes here are N-ary trees. This means that, in addition
 * to all of the data that each unique one holds, they all also 
 * hold references to their first child and next sibling, with
 * some exceptions
 */

//A generic AST node can be any AST node
typedef struct generic_ast_node_t generic_ast_node_t;

//What type is in the AST node?
typedef enum ast_node_type_t{
	AST_NODE_TYPE_PROG,
	AST_NODE_TYPE_ALIAS_STMT,
	AST_NODE_TYPE_FOR_LOOP_CONDITION,
	AST_NODE_TYPE_TERNARY_EXPRESSION,
	AST_NODE_TYPE_NAMESPACE_DECLARATION,
	AST_NODE_TYPE_IN_EXPRESSION,
	AST_NODE_TYPE_DECL_STMT,
	AST_NODE_TYPE_LET_STMT,
	AST_NODE_TYPE_IDLE_STMT,
	AST_NODE_TYPE_FUNC_DEF,
	AST_NODE_TYPE_FUNC_PREDCLARATION,
	AST_NODE_TYPE_CONSTANT,
	AST_NODE_TYPE_IDENTIFIER,
	AST_NODE_TYPE_EXPR_CHAIN, //For comma separated expressions
	AST_NODE_TYPE_ASNMNT_EXPR,
	AST_NODE_TYPE_BINARY_EXPR,
	AST_NODE_TYPE_POSTFIX_EXPR,
	AST_NODE_TYPE_UNARY_EXPR,
	AST_NODE_TYPE_POSTOPERATION, //Postincrement & postdecrement
	AST_NODE_TYPE_UNARY_OPERATOR,
	AST_NODE_TYPE_STRUCT_ACCESSOR,
	AST_NODE_TYPE_STRUCT_POINTER_ACCESSOR,
	AST_NODE_TYPE_UNION_ACCESSOR, //For accessing union types on the stack
	AST_NODE_TYPE_UNION_POINTER_ACCESSOR, //Accessing union pointers(->)
	AST_NODE_TYPE_ARRAY_ACCESSOR,
	AST_NODE_TYPE_FUNCTION_CALL,
	AST_NODE_TYPE_INDIRECT_FUNCTION_CALL, //An indirect call, for function pointers
	AST_NODE_TYPE_SYSTEM_CALL,
	AST_NODE_TYPE_TRUNCATING_CAST, //Truncating cast required
	AST_NODE_TYPE_CASE_STMT,
	AST_NODE_TYPE_C_STYLE_CASE_STMT, //With fallthrough
	AST_NODE_TYPE_DEFAULT_STMT,
	AST_NODE_TYPE_C_STYLE_DEFAULT_STMT, //With fallthrough
	AST_NODE_TYPE_LABEL_STMT,
	AST_NODE_TYPE_IF_STMT,
	AST_NODE_TYPE_ELSE_IF_STMT,
	AST_NODE_TYPE_JUMP_STMT,
	AST_NODE_TYPE_CONDITIONAL_JUMP_STMT,
	AST_NODE_TYPE_BREAK_STMT,
	AST_NODE_TYPE_CONTINUE_STMT,
	AST_NODE_TYPE_RET_STMT,
	AST_NODE_TYPE_RAISE_STMT,
	AST_NODE_TYPE_IGNORE_STMT,
	AST_NODE_TYPE_HANDLE_STMT,
	AST_NODE_TYPE_ERROR_HANDLE_STMT,
	AST_NODE_TYPE_SWITCH_STMT,
	AST_NODE_TYPE_C_STYLE_SWITCH_STMT, //Special kind of switch that's C-style
	AST_NODE_TYPE_WHILE_STMT,
	AST_NODE_TYPE_LOOP_STMT,
	AST_NODE_TYPE_DO_WHILE_STMT,
	AST_NODE_TYPE_FOR_STMT,
	AST_NODE_TYPE_COMPOUND_STMT,
	AST_NODE_TYPE_DEFER_STMT,
	AST_NODE_TYPE_ASM_INLINE_STMT,
	AST_NODE_TYPE_ARRAY_INITIALIZER_LIST,
	AST_NODE_TYPE_STRUCT_INITIALIZER_LIST,
	AST_NODE_TYPE_STRING_INITIALIZER,
	AST_NODE_TYPE_PARAMCOUNT_STMT,
	AST_NODE_TYPE_ELABORATIVE_PARAM_STMT,
	AST_NODE_TYPE_ERR_NODE, /* errors as values approach going forward */
} ast_node_type_t;


//What kind of address type specifier is it
typedef enum address_specifier_type_t{
	ADDRESS_SPECIFIER_ARRAY,
	ADDRESS_SPECIFIER_ADDRESS,
} address_specifier_type_t;

/**
 * Current implementation is an N-ary tree. Each node holds pointers to its
 * first child and next sibling. The generic node also holds a pointer 
 * to what the actual node is
*/
struct generic_ast_node_t{
	//What kind of node is it?
	ast_node_type_t ast_node_type;
	//These are the two pointers that make up the whole of the tree
	generic_ast_node_t* first_child;
	generic_ast_node_t* next_sibling;
	//What side is this node on
	side_type_t side;
	//The type address specifier - for types
	address_specifier_type_t address_type;
	//What is the inferred type of the node
	generic_type_t* inferred_type;
	//Variable/jump label holder
	symtab_variable_record_t* variable;
	//The symtab function record
	symtab_function_record_t* func_record;
	union{
		//The type record that we have
		symtab_type_record_t* type_record;
		//The signature for a callee in a function call
		function_type_t* callee_signature;
		//Field in a struct or union
		symtab_variable_record_t* field_variable;
		//For enum constants - we'll hold onto the enum type here too
		generic_type_t* enum_type;
		//For error types in a handles statement
		generic_type_t* error_type;
		//For any/all error types, we'll hold onto the actual value of the error here
		u_int32_t error_id;
		//The label record that we're storing
		symtab_label_record_t* label_record;
		//Hold the upper and lower bounds for switch statement values
		struct {
			//The upper and lower bound for switch statements
			int32_t lower_bound;
			int32_t upper_bound;
		} switch_bounds;
	} optional_storage;
	//Holds the token for what kind of constant it is
	ollie_token_t constant_type;
	//Storing the constant values
	union {
		int64_t signed_long_value;
		u_int64_t unsigned_long_value;
		int32_t signed_int_value;
		u_int32_t unsigned_int_value;
		int16_t signed_short_value;
		u_int16_t unsigned_short_value;
		double double_value;
		float float_value;
		int8_t signed_byte_value;
		u_int8_t unsigned_byte_value;
		char char_value;
	} constant_value;
	//The string value could hold an identifier, string constant, or it could hold
	//an assembly inline statement. It all depends based on context
	dynamic_string_t string_value;
	//What line number is this from
	u_int32_t line_number;
	//Store a binary operator(if one exists)
	ollie_token_t binary_operator;
	//Store a unary operator(if one exists)
	ollie_token_t unary_operator;
	//Is this assignable
	u_int8_t is_assignable;
	/**
	 * Does this AST subtree require memory access. This flag is *EXTREMELY* important
	 * for the CFG to generate correct code. If this flag is true on the LHS(SIDE_TYPE_LEFT),
	 * it will lead to us generating a "store" instruction in the CFG. If this is true on the
	 * RHS(SIDE_TYPE_RIGHT), it will lead to us generating a "load" instruction in the CFG
	 */
	u_int8_t memory_access_required;
	//Is the given statement(switch or in) eligible to internally be a true switch?
	u_int8_t is_switch_eligible;
	//Is the given in statement eligible to be turned into a conditional move chain
	u_int8_t is_conditional_move_eligible;
	/**
	 * Was this given node casted?
	 */
	u_int8_t was_casted;
	/**
	 * Return Region Forwarding(RRF) in OIR refers to the ability for us to 
	 * forward the region that we would copy a return-by-copy function's value
	 * into to the return by copy function itself, and have that function use
	 * it as return region. 
	 */
	u_int8_t is_return_region_forwarding_eligible;
	/**
	 * This union has two values:
	 *
	 * 1.) Is the given switch statement "exhaustive" - this is most usually false
	 * 2.) Is the given in statement "contiguous" - no gaps between values
	 */
	union {
		u_int8_t is_exhaustive_switch;
		u_int8_t is_contiguous_in;
	} switch_in_values;
};

/**
 * Initialize the AST system by creating the created_nodes
 * array
 */
void initialize_ast_system();

/**
 * Global node allocation function
 */
generic_ast_node_t* ast_node_alloc(ast_node_type_t ast_node_type, side_type_t side);

/**
 * Convert a given subtree starting at root to be of a specific side type. This is
 * really only ever used to convert from right to left but it's been made generic
 * for nicety. 
 *
 * When we do this, we will only ever convert the topmost node. All lower
 * nodes do not need to be converted to have the desired effect. This is especially
 * true for things like unary/postfix expressions, which may have, for instance,
 * a store expression whose offset is derived from a load
 */
void convert_subtree_to_given_side(generic_ast_node_t* root, side_type_t side);

/**
 * Propogate the no memory access needed flag down recursively until we hit a postfix
 * expression(our "root" in this case) or nothing. This is important because we cannot
 * be dereferencing(memory accessing) if we need to perform a copy assignment
 *
 * NOTE: This method is recursive which is why we are not inlining it
 */
void propogate_no_memory_access_required_flag(generic_ast_node_t* node);

/**
 * Perform a deep copy on a subtree
 *
 * NOTE: we only ever take the new "side" into account for the first node. All subsequent calls
 * will carry the side type from the clonee. This is done to avoid issues specifically with postfix
 * and unary operations
 */
generic_ast_node_t* duplicate_subtree(generic_ast_node_t* duplicatee, side_type_t side);

/**
 * A utility function for node duplication
 */
generic_ast_node_t* duplicate_node(generic_ast_node_t* node, side_type_t side);

/**
 * Does the subtree starting at "root" contain at any point an assignment(definition) of the
 * symtab variable passed in?
 */
u_int8_t does_subtree_define_variable(generic_ast_node_t* root, symtab_variable_record_t* variable);

/**
 * A helper function that will appropriately add a child node into the parent
 */
void add_child_node(generic_ast_node_t* parent, generic_ast_node_t* child);

/**
 * A helper function that will add a sibling node to the given node
 */
void add_sibling_node(generic_ast_node_t* node, generic_ast_node_t* new_sibling);

/**
 * Global tree deallocation function
 */
void ast_dealloc();

/**
 * Is the value of an ast_constant_node 0? Returns true if yes and false if not
 */
u_int8_t is_constant_node_value_0(generic_ast_node_t* constant_node);

/**
 * Is the value of an ast_constant_node 1? Returns true if yes and false if not
 */
u_int8_t is_constant_node_value_1(generic_ast_node_t* constant_node);

/**
 * Is the value of ast_constant_node negative?
 */
u_int8_t is_constant_node_value_negative(generic_ast_node_t* constant_node);

// ================================= Begin in-flight constant simplification subystem ========================================
/**
 * Remarks - the in flight constant simplification subystem is used by the parser to perform constant simplification before we
 * even get to the CFG. This allows us to save on memory allocation overhead and AST crawling once we get to the CFG constructor.
 * This subsystem on its face looks to be enormous - 1000s of lines - but really it is mostly just a bunch of switch statements
 * that exist to account for the implicit type conversions when operations happen on different types of constants(think signed int > unsigned int)
 */

/**
 * This helper function negates a constant node's value
 */
void negate_constant_value(generic_ast_node_t* constant_node);

/**
 * This helper function decrements a constant node's value
 */
void decrement_constant_value(generic_ast_node_t* constant_node);

/**
 * This helper function increments a constant node's value
 */
void increment_constant_value(generic_ast_node_t* constant_node);

/**
 * This helper function will logically not a consant node's value
 */
void bitwise_not_constant_value(generic_ast_node_t* constant_node);

/**
 * This helper function will logically not a consant node's value
 */
void logical_not_constant_value(generic_ast_node_t* constant_node);

/**
 * Emit the product of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 * constant2
 */
void multiply_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the quotient of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 / constant2
 */
void divide_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the modulo of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 % constant2
 */
void mod_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the sum of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 + constant2
 */
void add_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the right shift of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 >> constant2
 */
void right_shift_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the left shift of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 << constant2
 */
void left_shift_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the difference of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 - constant2
 */
void subtract_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the bitwise or of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 | constant2
 */
void bitwise_or_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the bitwise and of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 & constant2
 */
void bitwise_and_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the exclusive or of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 ^ constant2
 */
void bitwise_exclusive_or_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the != of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 != constant2
 */
void not_equals_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the == of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 == constant2
 */
void equals_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the > of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 > constant2
 */
void greater_than_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the >= of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 >= constant1 > constant2
 */
void greater_than_or_equal_to_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the < of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 < constant2
 */
void less_than_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Emit the <= of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 <= constant2
 */
void less_than_or_equal_to_constant_nodes(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);

/**
 * Return whether or not two constant nodes are considered equal. This rule will *not* modify
 * any of the existing constant nodes themselves in comparison to other rules
 */
u_int8_t constant_nodes_equal(generic_ast_node_t* constant_node1, generic_ast_node_t* constant_node2);
// ================================= End in-flight constant simplification subystem ========================================

/**
 * Coerce a constant node's value to fit the value of it's "inferred type". This should be used after
 * we've done some constant operations inside of the parser that may require us to update the internal
 * constant type
 */
void coerce_constant(generic_ast_node_t* constant_node);

#endif /* AST_T */
