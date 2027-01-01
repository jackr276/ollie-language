/**
 * Author: Jack Robbins
 *
 * This file contains the implementation for the APIs defined in the header file of the same name
 *
 * The instruction selector for Ollie is what's known as a peephole selector. We crawl the entirety
 * of the generated LLIR(OIR) that we're given. We then simplify various known patterns and finally we convert the resultant 
 * simplified OIR into assembly using a variety of patten matching
*/

#include "instruction_selector.h"
#include "../utils/queue/heap_queue.h"
#include "../utils/hash_set/hash_set.h"
#include "../utils/value_numbering_table/value_numbering_table.h"
#include "../utils/use_count_tracker/use_count_tracker.h"
#include "../graph_analyzer/graph_analyzer.h"
#include "../optimizer/optimizer.h"
#include "../utils/constants.h"
#include "../utils/simulator/simulator.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/types.h>
#include <threads.h>

//We'll need this a lot, so we may as well have it here
static generic_type_t* double_quad_word;
static generic_type_t* f64;
static generic_type_t* f32;
static generic_type_t* u64;
static generic_type_t* i64;
static generic_type_t* u32;
static generic_type_t* i32;
static generic_type_t* u16;
static generic_type_t* i16;
static generic_type_t* u8;
static generic_type_t* char_pointer;

//The dynamic string that we reuse for searching
static dynamic_string_t value_name_searcher_string;
//A holder for the stack pointer
static three_addr_var_t* stack_pointer_variable;
//A holder for the instruction pointer
static three_addr_var_t* instruction_pointer_variable;
//A reference to our CFG
static cfg_t* cfg_reference;

//Generic reusable BFS traversal queue
static heap_queue_t bfs_traversal_queue;

//Maintain a reference to the use count tracker
static use_count_tracker_t use_count_tracker;

/**
 * Predeclare struct types for use later on
 */
typedef struct instruction_window_t instruction_window_t;
typedef struct instruction_copy_pair_t instruction_copy_pair_t;
typedef struct operand_value_t operand_value_t;
typedef struct phi_resolver_params_t phi_resolver_params_t;

/**
 * What is the alignment type for a given variable. Most of the time
 * this will be "don't care"
 */
typedef enum {
	ALIGNMENT_TYPE_DONT_CARE,
	ALIGNMENT_TYPE_GUARANTEED,
	ALIGNMENT_TYPE_NOT_GUARANTEED
} alignment_type_t;


/**
 * What kind of insertion do we want? Do we want to insert before
 * or after a given instruction?
 */
typedef enum {
	INSERTION_ORDER_BEFORE,
	INSERTION_ORDER_AFTER
} insertion_order_t ;

/**
 * What side are our addressing operands in question on? Is it on the source side
 * or the destination side. This is used to make our combiner functions reusable
 */
typedef enum {
	ADDRESSING_OPERANDS_SIDE_SOURCE,
	ADDRESSING_OPERANDS_SIDE_DEST,
} addressing_operands_side_t;


/**
 * We can have either a constant or variable operand
 */
typedef enum {
	OPERAND_TYPE_CONST,
	OPERAND_TYPE_VAR
} operand_type_t;


//Define the instructions per window
#define INSTRUCTIONS_PER_WINDOW 3

/**
 * Tagged union used in conditional move lowering
 * that stores constants or variables
 */
struct operand_value_t {
	union {
		three_addr_const_t* constant_value;
		three_addr_var_t* variable_value;
	} value;
	operand_type_t type;
};

/**
 * The widow that we have here will store three instructions at once. This allows
 * us to look at three instruction patterns at any given time.
 */
struct instruction_window_t{
	//We store three instructions and a status
	instruction_t* instruction1;
	instruction_t* instruction2;
	instruction_t* instruction3;
};

/**
 * This struct packages everything that we need for each call to resolve_phi_edge
 * and resolve_phi_block. The paramaeters are:
 * 	
 * 	1.) Result type - the generic type of the final phi assignee
 * 	2.) Block values - hash set that maps block to variable value
 * 	3.) Branching blocks - the predetermined set of all branching blocks
 * 	4.) Region exit block - the block that ends the branching region
 * 	5.) First visited branch - dynamic reference to the very first block we visit
 * 	6.) Last visited branch - dynamic reference to the very last block we visit
 */
struct phi_resolver_params_t {
	generic_type_t* result_type;
	hash_set_t* block_values;
	dynamic_array_t* branching_blocks;
	basic_block_t* region_exit_block;
	basic_block_t** first_visited_branch;
	basic_block_t** last_visited_branch;
};


//Predeclared functions for reference
static instruction_t* emit_register_movement_instruction_directly(three_addr_var_t* destination_register, three_addr_var_t* source_register);
static void convert_array_initializer_into_OIR_stores(addressing_operands_t* base_address, three_addr_initializer_t* array_initializer, instruction_t* original_instruction);
static void convert_struct_initializer_into_OIR_stores(addressing_operands_t* base_address, three_addr_initializer_t* struct_initializer, instruction_t* original_instruction);
static three_addr_var_t* resolve_phi_edge(basic_block_t* originating_block, cfg_edge_t* edge, phi_resolver_params_t* params);
static inline three_addr_var_t* create_and_insert_converting_move_instruction(instruction_t* after_instruction, three_addr_var_t* source, generic_type_t* destination_type);
static inline u_int8_t does_statement_use_fp_comparison(instruction_t* statement);
static instruction_t* generate_OIR_lea_from_addressing_operands(addressing_operands_t* address_operands, three_addr_var_t* assignee);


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
 * This simple helper first cleans up the old control flow relations(dominators, dominance frontiers, etc) for a given function
 * and then recomputes them all. This is usually only done after some kind of mark/sweep/clean pass where we may end up
 * with blocks that are useless
 */
static inline void recompute_all_control_flow_relations_for_function(dynamic_array_t* function_blocks, basic_block_t* function_entry_block, basic_block_t* function_exit_block){
	/**
	 * We must first now delete all unreachable blocks that may have now been orphanced
	 */
	delete_all_unreachable_blocks(function_entry_block, function_blocks);

	/**
	 * First clean up all of the existing control relations
	 */
	cleanup_all_control_relations(function_blocks);

	/**
	 * Now let the graph analyzer go through and recalculate everything else
	 */
	calculate_all_control_flow_relations_for_function(function_entry_block, function_exit_block, function_blocks);
}


/**
 * Perform a complete clone of the given addressing operands from the source into the destination. Once
 * done, the destination operands will share no memory with the source operands
 */
static inline void clone_addressing_operands_into_given(addressing_operands_t* destination, addressing_operands_t* source){
	destination->addressing_mode = source->addressing_mode;

	if(source->address_operand1 != NULL){
		destination->address_operand1 = emit_var_copy(source->address_operand1);
	}

	if(source->address_operand2 != NULL){
		destination->address_operand2 = emit_var_copy(source->address_operand2);
	}

	if(source->address_offset != NULL){
		destination->address_offset = emit_constant_copy(source->address_offset);
	}

	if(source->rip_offset_var != NULL){
		destination->rip_offset_var = emit_var_copy(source->rip_offset_var);
	}

	destination->address_multiplier = source->address_multiplier;
}


/**
 * Is the given type always assigned by copy?
 */
static inline u_int8_t is_type_assigned_by_copy(generic_type_t* type){
	switch(type->type_class){
		case TYPE_CLASS_UNION:
		case TYPE_CLASS_STRUCT:	
			return TRUE;
		default:
			return FALSE;
	}
}

/*
 * An instruction copy pair struct contains a load and a store
 * instruction. The result of the load is the source for the store
 */
struct instruction_copy_pair_t {
	instruction_t* load_instruction;
	instruction_t* store_instruction;
};

/**
 * Simple utility for us to print out an instruction window in its three address code
 * (before instruction selection) format
 */
static void print_instruction_window_three_address_code(instruction_window_t* window){
	printf("----------- Instruction Window ------------\n");
	//We'll just print out all three instructions
	if(window->instruction1 != NULL){
		print_three_addr_code_stmt(stdout, window->instruction1);
	} else {
		printf("EMPTY\n");
	}

	if(window->instruction2 != NULL){
		print_three_addr_code_stmt(stdout, window->instruction2);
	} else {
		printf("EMPTY\n");
	}
	
	if(window->instruction3 != NULL){
		print_three_addr_code_stmt(stdout, window->instruction3);
	} else {
		printf("EMPTY\n");
	}

	printf("-------------------------------------------\n");
}


/**
 * Simple utility for us to print out an instruction window in the post
 * instruction selection format
 */
static void print_instruction_window(instruction_window_t* window){
	printf("----------- Instruction Window ------------\n");
	//We'll just print out all three instructions
	if(window->instruction1 != NULL){
		print_instruction(stdout, window->instruction1, PRINTING_VAR_IN_INSTRUCTION);
	} else {
		printf("EMPTY\n");
	}

	if(window->instruction2 != NULL){
		print_instruction(stdout, window->instruction2, PRINTING_VAR_IN_INSTRUCTION);
	} else {
		printf("EMPTY\n");
	}
	
	if(window->instruction3 != NULL){
		print_instruction(stdout, window->instruction3, PRINTING_VAR_IN_INSTRUCTION);
	} else {
		printf("EMPTY\n");
	}

	printf("-------------------------------------------\n");
}


/**
 * Run through an entire array of function blocks and reset the status for
 * every single one. We assume that the caller knows what they are doing, and
 * that the blocks inside of the array are really the correct blocks
 */
static inline void reset_visited_status_for_function(dynamic_array_t* function_blocks){
	//Run through all of the blocks
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		//Extract the current block
		basic_block_t* current = dynamic_array_get_at(function_blocks, i);

		//Flag it as false
		current->visited = FALSE;
	}
}


/**
 * Get the side for the addressing operands(source or dest) based on the type of statement. By
 * the time that we're calling this, this should all be mutually exclusive, so nothing like a memory
 * copy where both source and dest are addressing modes should be happening here
 */
static inline addressing_operands_side_t get_addressing_operand_side_for_statement(instruction_t* statement){
	switch(statement->statement_type){
		case THREE_ADDR_CODE_BIN_OP_STMT:
		case THREE_ADDR_CODE_LEA_STMT:
		case THREE_ADDR_CODE_LOAD_STATEMENT:
			return ADDRESSING_OPERANDS_SIDE_SOURCE;

		case THREE_ADDR_CODE_STORE_STATEMENT:
		case THREE_ADDR_CODE_INITIALIZER_STMT:
			return ADDRESSING_OPERANDS_SIDE_DEST;
		
		default:
			trigger_ice_panic("Invalid operand side request for given statement type");
			return ADDRESSING_OPERANDS_SIDE_DEST;
	}
}


/**
 * Get a pointer to the addressing operands for our given statement
 */
static inline addressing_operands_t* get_addressing_operands_for_statement(instruction_t* statement){
	if(get_addressing_operand_side_for_statement(statement) == ADDRESSING_OPERANDS_SIDE_SOURCE){
		return &(statement->operands.oir.source_address_expression);
	} else {
		return &(statement->operands.oir.destination_address_expression);
	}
}


/**
 * Is the given f32 negative? We need to use bit manipulation to deterine
 * this because regular float equality will not detect cases like -0.0 == 0.0
 */
static inline u_int8_t is_f32_negative(float value){
	//Get the float as an int without going through a conversion
	u_int32_t float_as_int = *(u_int32_t*)(&value);

	//We can extract the sign bit by getting MSB
	u_int32_t sign_bit = (float_as_int >> 31);

	return sign_bit == 1 ? TRUE : FALSE;
}


/**
 * Is the given f64 negative? We need to use bit manipulation to deterine
 * this because regular float equality will not detect cases like -0.0 == 0.0
 */
static inline u_int8_t is_f64_negative(double value){
	//Get the double as a long without going through a conversion
	u_int64_t double_as_long = *(u_int64_t*)(&value);

	//We can extract the sign bit by getting MSB
	u_int64_t sign_bit = (double_as_long >> 63);

	return sign_bit == 1 ? TRUE : FALSE;
}


/**
 * Quick helper to see if an instruction is a binary operation with a constant - this
 * also handles NULL checking
 */
static inline u_int8_t is_instruction_binary_operation_with_const(instruction_t* instruction){
	if(instruction == NULL){
		return FALSE;
	}

	if(instruction->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT){
		return TRUE;
	} else {
		return FALSE;

	}
}


/**
 * Quick helper to see if an instruction is a binary operation - this
 * also handles NULL checking
 */
static inline u_int8_t is_instruction_binary_operation(instruction_t* instruction){
	if(instruction == NULL){
		return FALSE;
	}

	if(instruction->statement_type == THREE_ADDR_CODE_BIN_OP_STMT){
		return TRUE;
	} else {
		return FALSE;

	}
}


/**
 * Is a given variable a memory address variable
 */
static inline u_int8_t is_memory_address_variable(three_addr_var_t* variable){
	//Sanity check
	if(variable == NULL){
		return FALSE;
	}

	switch(variable->variable_type){
		case VARIABLE_TYPE_MEMORY_ADDRESS:
		case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is a given type pass-by-copy? As of right now the only types that are
 * are structs and unions but this may change
 */
static inline u_int8_t is_pass_by_copy_type(generic_type_t* type){
	switch(type->type_class){
		case TYPE_CLASS_UNION:
		case TYPE_CLASS_STRUCT:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Does the given addressing mode make use of the address mulitplier field? This quick helper
 * will let us find out
 */
static inline u_int8_t does_addressing_mode_use_multiplier(memory_addressing_mode_t mode){
	switch(mode){
		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_INDEX_AND_SCALE:
		case ADDRESSING_MODE_REGISTERS_AND_SCALE:
			return TRUE;
		default:
			return FALSE;
	}
}



/**
 * Does the given addressing mode make use of the offset constant field? This quick helper
 * will let us find out
 */
static inline u_int8_t does_addressing_mode_use_offset_constant(memory_addressing_mode_t mode){
	switch(mode){
		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_OFFSET_ONLY:
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET:
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Does the given addressing mode use the first address operand?
 */
static inline u_int8_t does_addressing_mode_use_address_operand1(memory_addressing_mode_t mode){
	switch(mode){
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY:
		case ADDRESSING_MODE_OFFSET_ONLY:
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET:
		case ADDRESSING_MODE_RIP_RELATIVE:
		case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_REGISTERS_ONLY:
		case ADDRESSING_MODE_REGISTERS_AND_SCALE:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Does the given addressing mode use the second address operand?
 */
static inline u_int8_t does_addressing_mode_use_address_operand2(memory_addressing_mode_t mode){
	switch(mode){
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET:
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_REGISTERS_ONLY:
		case ADDRESSING_MODE_REGISTERS_AND_SCALE:
		case ADDRESSING_MODE_INDEX_AND_SCALE:
		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is the given instruction some kind of memory movement instruction? This applies to loads and stores. This
 * rule will also check to see if the instruction is NULL
 */
static inline u_int8_t is_memory_movement_operation(instruction_t* instruction){
	if(instruction == NULL){
		return FALSE;
	}

	switch(instruction->statement_type){
		case THREE_ADDR_CODE_LOAD_STATEMENT:
		case THREE_ADDR_CODE_STORE_STATEMENT:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Does the given statement use a source addressing operation? Statements like lea's,
 * loads and memory copies do
 */
static inline u_int8_t does_statement_use_source_addressing_operation(instruction_t* instruction){
	if(instruction == NULL){
		return FALSE;
	}

	/**
	 * If we use any addressing mode at all, then this counts as an addressing mode
	 * instruction
	 */
	if(instruction->operands.oir.source_address_expression.addressing_mode != ADDRESSING_MODE_NONE){
		return TRUE;
	} else {
		return FALSE;
	}
}


/**
 * Does the given statement use a destination addressing operation? Statements like stores,
 * initializers and memory copies do
 */
static inline u_int8_t does_statement_use_destination_addressing_operation(instruction_t* instruction){
	if(instruction == NULL){
		return FALSE;
	}

	/**
	 * If we use any addressing mode at all, then this counts as an addressing mode
	 * instruction
	 */
	if(instruction->operands.oir.destination_address_expression.addressing_mode != ADDRESSING_MODE_NONE){
		return TRUE;
	} else {
		return FALSE;
	}
}


/**
 * Is the given variable a single use temp var variable?
 */
static inline u_int8_t is_variable_single_use_temp_var(three_addr_var_t* variable){
	if(variable == NULL){
		return FALSE;
	}

	//Must be a temp var specifically
	if(variable->variable_type != VARIABLE_TYPE_TEMP){
		return FALSE;
	}

	//We only want variables that are used exactly once
	return get_use_count_by_id(&use_count_tracker, variable->variable_id) <= 1 ? TRUE : FALSE;
}



/**
 * For binary operation instructions, we store their overall "destination type" inside of the "result_type" field.
 * However, due to legacy implementations, this field is not always going to be populated. This special unpacker
 * function here will contain all the logic for every kind of binary operation to unpack and return that field
 */
static inline generic_type_t* get_destination_type_for_binary_operation_instruction(instruction_t* instruction){
	//First thing we do is default to using the type storage field
	generic_type_t* destination_type = instruction->type_storage.result_type;

	/**
	 * If that ended up being NULL, now we'll have to go into our specific
	 * decision logic based on what kind of binary operation it is
	 */
	if(destination_type == NULL){
		switch(instruction->op){
			case PLUS:
			case MINUS:
			case L_SHIFT:
			case R_SHIFT:
			case SINGLE_OR:
			case SINGLE_AND:
			case CARROT:
			case MOD:
			case STAR:
			case F_SLASH: {
				destination_type = instruction->operands.oir.assignee->type;
				break;
			}

			/**
			 * Relational operators follow a different pattern than above. We still
			 * attempt to get the result type from the type storage, but if we cannot
			 * find it, then we have to rely on a special helper to get the operand
			 * type for a logical operation. Still this relies on acutal three address
			 * variables, and if we don't have those, then we have to resort to exclusively
			 * using the op1 type
			 */
			case L_THAN:
			case G_THAN:
			case L_THAN_OR_EQ:
			case G_THAN_OR_EQ:
			case DOUBLE_EQUALS:
			case NOT_EQUALS: {
				generic_type_t* op1_type = instruction->operands.oir.operand1->type;
				generic_type_t* op2_type = NULL;

				if(instruction->operands.oir.operand2 != NULL){
					op2_type = instruction->operands.oir.operand2->type;
				} else {
					if(instruction->memory_access_type == NO_MEMORY_ACCESS){
						op2_type = instruction->operands.oir.constant_operand->type;
					} else {
						op2_type = instruction->type_storage.memory_read_write_type;
					}

				}

				/**
				 * Use the helper to get the actual type regarldess of how we ended up here
				 */
				destination_type = get_operand_type_for_relational_operation(cfg_reference->type_symtab, op1_type, op2_type); 

				break;
			}

			/**
			 * For logical and/or, we will be grabbing the *assignee* type if we are unable to determine the
			 * destination type from the type storage field on the instruction
			 */
			case DOUBLE_AND:
			case DOUBLE_OR: {
				destination_type = instruction->operands.oir.assignee->type;
				break;
			}

			default: {
				trigger_ice_panic("Unrecognized binary operator in destination type determinator");
			}
		}
	}

	return destination_type;
}


/**
 * Is the given expression eligible for value numbering? Note that all
 * expressions will have the algorithm run, but only expressions that
 * we explicitly approve of here will attempt to be subsituted for
 *
 * NOTE: we actually have support for lea statements, but it was found that
 * having lea staements work like this without rematerialization is actually
 * worse than just having lea's plainly
 */
static inline u_int8_t is_statement_eligible_for_value_numbering(instruction_t* statement){
	switch(statement->statement_type){
		//These are only eligible if there is no memory access
		case THREE_ADDR_CODE_BIN_OP_STMT:
			return statement->memory_access_type == NO_MEMORY_ACCESS ? TRUE : FALSE;

		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
		//case THREE_ADDR_CODE_LEA_STMT:
			return TRUE;

		default:
			return FALSE;
	}
}


/**
 * Is a type an unsigned 64 bit type? This is used for type conversions in 
 * the instruction selector
 */
static inline u_int8_t is_type_unsigned_64_bit(generic_type_t* type){
	//Switch based on the class
	switch(type->type_class){
		//These are memory addresses - so yes
		case TYPE_CLASS_POINTER:
		case TYPE_CLASS_ARRAY:
		case TYPE_CLASS_STRUCT:
			return TRUE;

		//Let's see what we have here
		case TYPE_CLASS_BASIC:
			//If it's a u64 then yes
			if(type->basic_type_token == U64){
				return TRUE;
			}

			return FALSE; 

		//By default fail out
		default:
			return FALSE;
	}
}


/**
 * Is a type lea compatible? Types are only lea compatible if they
 * are 32 or 64 bit integers. Everything else is not compatible
 */
static inline u_int8_t is_type_lea_compatible(generic_type_t* type){
	switch(type->type_class){
		case TYPE_CLASS_BASIC:
			switch(type->basic_type_token){
				case U32:
				case I32:
				case I64:
				case U64:
					return TRUE;
				default:
					return FALSE;
			}

		case TYPE_CLASS_POINTER:
			return TRUE;

		default:
			return FALSE;
	}
}


/**
 * Is the given type a 32 bit integer type?
 */
static inline u_int8_t is_type_32_bit_int(generic_type_t* type){
	//If it's not a basic type we're done
	if(type->type_class != TYPE_CLASS_BASIC){
		return FALSE;
	}

	//Otherwise it is a basic type
	switch(type->basic_type_token){
		//Our only real cases here
		case U32:
		case I32:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is the given type a floating point value
 */
static inline u_int8_t is_type_floating_point(generic_type_t* type){
	//If it's not a basic type we're done
	if(type->type_class != TYPE_CLASS_BASIC){
		return FALSE;
	}

	//Otherwise it is a basic type
	switch(type->basic_type_token){
		//Our only real cases here
		case F32:
		case F64:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is the given instruction a conversion instruction with an SSE destination register?
 *
 * Examples are statements like CVTSI2SDL, which take an i32 and turn it into an f64 
 */
static inline u_int8_t is_integer_to_sse_conversion_instruction(instruction_type_t instruction_type){
	switch(instruction_type){
		case CVTSI2SDL:
		case CVTSI2SDQ:
		case CVTSI2SSL:
		case CVTSI2SSQ:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Simple helper to tell if a block ends in a branch or not
 */
static inline u_int8_t does_block_end_in_branch(basic_block_t* block){
	if(block->exit_statement->statement_type == THREE_ADDR_CODE_BRANCH_STMT){
		return TRUE;
	} else {
		return FALSE;
	}
}


/**
 * Simple helper to tell if a block ends in an unconditional jump or not
 */
static inline u_int8_t does_block_end_in_unconditional_jump(basic_block_t* block){
	if(block->exit_statement->statement_type == THREE_ADDR_CODE_JUMP_STMT){
		return TRUE;
	} else {
		return FALSE;
	}
}


/**
 * Does the block that we're passing in end in a direct(jmp) jump to
 * the very next block. If so, we'll return what block the jump goes to.
 * If not, we'll return null.
 */
static inline basic_block_t* does_block_end_in_jump(basic_block_t* block){
	//If it's null then leave
	if(block->exit_statement == NULL){
		return NULL;
	}

	switch(block->exit_statement->statement_type){
		case THREE_ADDR_CODE_JUMP_STMT:
			return block->exit_statement->branch_info.if_block;

		case THREE_ADDR_CODE_BRANCH_STMT:
			return block->exit_statement->branch_info.else_block;

		default:
			return NULL;
	}
}


/**
 * We want the function-level CFG to be stored in a way that optimizes jmp instructions
 * being one after the other. This is done with a breadth-first traversal of the simplified
 * function level CFG
 *
 * One special consideration we'll take is ordering nodes with a given jump next to eachother.
 * For example, if block .L15 ends in a direct jump to .L16, we'll endeavor to have .L16 right
 * after .L15 so that in a later stage, we can eliminate that jump.
 */
static void order_function_blocks(dynamic_array_t* function_blocks, basic_block_t* function_entry){
	/**
	 * Step 1: run through all function blocks and reset all of the direct successors
	 * and visited statuses
	 */
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);
		block->visited = FALSE;
		block->direct_successor = NULL;
	}

	/**
	 * Wipe whatever is in here away so we're ready to use it again for our traversal
	 */
	heap_queue_clear(&bfs_traversal_queue);

	/**
	 * First enqueue the function entry block. Then, so long as the
	 * queue is not empty we keep traversing it.
	 */
	basic_block_t* previous_block = NULL;
	enqueue(&bfs_traversal_queue, function_entry);
	while(queue_is_empty(&bfs_traversal_queue) == FALSE){
		/**
		 * Get the current block off of the queue. If it's already been
		 * visited we can just continue along
		 */
		basic_block_t* current = dequeue(&bfs_traversal_queue);
		if(current->visited == TRUE){
			continue;
		}

		/**
		 * If the previous block is not NULL, we'll need to create
		 * a link using the direct successor field between the previous
		 * and current blocks
		 */
		if(previous_block != NULL){
			previous_block->direct_successor = current;
		}

		/**
		 * The current block has been visited and it
		 * is now the previous block
		 */
		current->visited = TRUE;
		previous_block = current;

		/**
		 * If we can determine the jump that this block ends in, we will
		 * enqueue that first. This will let the blocks that we jump to directly
		 * show up right after the jump, allowing us to remove the jump
		 */
		basic_block_t* ending_jump = does_block_end_in_jump(current);
		if(ending_jump != NULL && ending_jump->visited == FALSE){
			enqueue(&bfs_traversal_queue, ending_jump);

		/**
		 * If we couldn't add it be sure to NULL it out to avoid it being
		 * skipped down the line
		 */
		} else {
			ending_jump = NULL;
		}

		/**
		 * Now go through and enqueue all the successors. Make sure that we're
		 * only enqueueing ones that have not been visited
		 */
		for(int32_t i = 0; i < current->successors.current_index; i++){
			basic_block_t* successor = get_edge_at_index(&(current->successors), i)->block;
			
			/**
			 * We've already added the ending jump so don't readd it
			 */
			if(successor == ending_jump){
				continue;
			}

			/**
			 * Already visited so skip it
			 */
			if(successor->visited == TRUE){
				continue;
			}

			/**
			 * Skip every empty block. This is mostly just to avoid
			 * the virtual exit block
			 */
			if(successor->leader_statement == NULL){
				successor->visited = TRUE;
				continue;
			}

			/**
			 * Otherwise we can enqueue this
			 */
			enqueue(&bfs_traversal_queue, successor);
		}
	}
}


/**
 * Run through all functions and invoke the orderer on them all. This should
 * only be used if you explicitly want to order every single function
 */
static inline void order_all_functions(cfg_t* cfg){
	/**
	 * Run through all functions and just invoke the helper for each one
	 */
	for(int32_t i = 0; i < cfg->function_entry_blocks.current_index; i++){
		basic_block_t* function_entry = dynamic_array_get_at(&(cfg->function_entry_blocks), i);
		dynamic_array_t* function_blocks = &(function_entry->function_defined_in->function_blocks);
		
		order_function_blocks(function_blocks, function_entry);
	}
}


/**
 * Run through using the direct successor strategy and print all ordered blocks.
 * We print much less here than the debug printer in the CFG, because all dominance
 * relations are now useless
 */
static inline void print_ordered_blocks(cfg_t* cfg, instruction_printing_mode_t mode){
	for(int32_t i = 0; i < cfg->function_entry_blocks.current_index; i++){
		basic_block_t* current = dynamic_array_get_at(&(cfg->function_entry_blocks), i);

		while(current != NULL){
			print_ordered_block(stdout, current, mode);
			current = current->direct_successor;
		}
	}

	//Print all global variables after the blocks
	print_all_global_variables(stdout, &(cfg->global_variables));

	//Print all of the local constants as well
	print_local_constants(stdout, &(cfg->local_string_constants), &(cfg->local_f32_constants), &(cfg->local_f64_constants), &(cfg->local_xmm128_constants));
}


/**
 * Take the binary logarithm of something that we already know
 * is a power of 2. 
 *
 * IMPORTANT: This function will *only* work with values that are already
 * known to be powers of 2. If you pass in something that isn't a power of 2,
 * the answer *will* be wrong
 *
 * Here's how this works:
 * Take 8: 1000, which is 2^3
 *
 * 1000 >> 1 = 0100 != 1, current power: 1
 * 0100 >> 1 = 0010 != 1, current power: 2 
 * 0010 >> 1 = 0001 != 1, current power: 3 
 *
 */
static inline u_int32_t log2_of_known_power_of_2(u_int64_t value){
	//Store a counter, initialize to 0
	u_int32_t counter = 0;

	//So long as we can shift to the left
	while(value != 1){
		//One more power here
		counter++;
		//Go back by 1
		value = value >> 1;
	}

	return counter;
}


/**
 * Take the binary log of a constant and return the value. The constant
 * itself remains unmodified
 */
static u_int32_t log2_of_constant(three_addr_const_t* constant){
	//Switch based on the type
	switch(constant->const_type){
		case INT_CONST:
			return log2_of_known_power_of_2(constant->constant_value.signed_integer_constant);

		case INT_CONST_FORCE_U:
			return log2_of_known_power_of_2(constant->constant_value.unsigned_integer_constant);

		case LONG_CONST:
			return log2_of_known_power_of_2(constant->constant_value.signed_long_constant);

		case LONG_CONST_FORCE_U:
			return log2_of_known_power_of_2(constant->constant_value.unsigned_long_constant);

		case SHORT_CONST:
			return log2_of_known_power_of_2(constant->constant_value.signed_short_constant);

		case SHORT_CONST_FORCE_U:
			return log2_of_known_power_of_2(constant->constant_value.unsigned_short_constant);

		case BYTE_CONST:
			return log2_of_known_power_of_2(constant->constant_value.signed_byte_constant);

		case BYTE_CONST_FORCE_U:
			return log2_of_known_power_of_2(constant->constant_value.unsigned_byte_constant);

		case CHAR_CONST:
			return log2_of_known_power_of_2(constant->constant_value.char_constant);

		//We should never get here
		default:
			fprintf(stderr, "Fatal internal compiler error: unrecognized constant type found in log2 helper\n");
			exit(1);
	}
}


/**
 * Take in a constant and update it with its binary log value
 */
static void update_constant_with_log2_value(three_addr_const_t* constant){
	//Switch based on the type
	switch(constant->const_type){
		case INT_CONST:
			constant->constant_value.signed_integer_constant = log2_of_known_power_of_2(constant->constant_value.signed_integer_constant);
			break;

		case INT_CONST_FORCE_U:
			constant->constant_value.unsigned_integer_constant = log2_of_known_power_of_2(constant->constant_value.unsigned_integer_constant);
			break;

		case LONG_CONST:
			constant->constant_value.signed_long_constant = log2_of_known_power_of_2(constant->constant_value.signed_long_constant);
			break;

		case LONG_CONST_FORCE_U:
			constant->constant_value.unsigned_long_constant = log2_of_known_power_of_2(constant->constant_value.unsigned_long_constant);
			break;

		case SHORT_CONST:
			constant->constant_value.signed_short_constant = log2_of_known_power_of_2(constant->constant_value.signed_short_constant);
			break;

		case SHORT_CONST_FORCE_U:
			constant->constant_value.unsigned_short_constant = log2_of_known_power_of_2(constant->constant_value.unsigned_short_constant);
			break;

		case BYTE_CONST:
			constant->constant_value.signed_byte_constant = log2_of_known_power_of_2(constant->constant_value.signed_byte_constant);
			break;

		case BYTE_CONST_FORCE_U:
			constant->constant_value.unsigned_byte_constant = log2_of_known_power_of_2(constant->constant_value.unsigned_byte_constant);
			break;

		case CHAR_CONST:
			constant->constant_value.char_constant = log2_of_known_power_of_2(constant->constant_value.char_constant);
			break;

		//We should never get here
		default:
			break;
	}
}


/**
 * Initialize the instruction window by taking in the first 3 values in the head block
 */
static instruction_window_t initialize_instruction_window(basic_block_t* head){
	//Grab the window
	instruction_window_t window = {NULL, NULL, NULL};

	//The first instruction is the leader statement
	window.instruction1 = head->leader_statement;

	//If this is null(possible but rare), just give it back
	if(window.instruction1 == NULL){
		return window;
	}

	//Instruction 2 is next to the head
	window.instruction2 = window.instruction1->next_statement;

	//If this isn't null, 3 is this guy's next one
	if(window.instruction2 != NULL){
		window.instruction3 = window.instruction2->next_statement;
	}
	
	//And now we give back the window
	return window;
}


/**
 * Reconstruct the instruction window after some kind of deletion/reordering
 *
 * The "seed" is always the first instruction, it's what we use to set the rest up
 */
static inline void reconstruct_window(instruction_window_t* window, instruction_t* seed){
	//Instruction 1 is always the seed
	window->instruction1 = seed;

	//The second one always comes after here
	instruction_t* second = seed->next_statement;

	//This is always the next statement
	window->instruction2 = second;

	//If second is not null, third is just what is after second
	if(second != NULL){
		window->instruction3 = second->next_statement;
	} else {
		window->instruction3 = NULL;
	}
}


/**
 * Advance the window up by 1 instruction. This means that the lowest instruction slides
 * out of our window, and the one next to the highest instruction slides into it
 */
static inline instruction_window_t* slide_window(instruction_window_t* window){
	//Instruction1 becomes instruction 2
	window->instruction1 = window->instruction2;
	//Instruction2 becomes instruction3
	window->instruction2 = window->instruction3;

	//Instruction3 becomes what's next to instruction 2
	if(window->instruction2 != NULL){
		window->instruction3 = window->instruction2->next_statement;
	} else {
		window->instruction3 = NULL;
	}

	//Give it back
	return window;
}


/**
 * Can an assignment statement be optimized away? If the assignment statement
 * involves converting between types, or it involves memory indirection, then
 * we cannot simply remove it
 */
static inline u_int8_t can_assignment_instruction_be_removed(instruction_t* assignment_instruction){
	//If this is a constant assignment, then yes we can
	if(assignment_instruction->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT){
		return TRUE;
	}

	/**
	 * If we require a converting move then the assignment instruction cannot be removed
	 */
	if(is_converting_move_required(assignment_instruction->operands.oir.assignee->type, 
									assignment_instruction->operands.oir.operand1->type) == TRUE){
		return FALSE;
	}

	//Otherwise if we get here, then we can
	return TRUE;
}


/**
 * Can we do an inplace constant operation? Currently we only
 * do these for *, + and -
 */
static inline u_int8_t binary_operator_valid_for_inplace_constant_match(ollie_token_t op){
	switch(op){
		case PLUS:
		case MINUS:
		case STAR:
		case R_SHIFT:
		case L_SHIFT:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Helper function that does any needed checks before upping the count. As of right
 * now it's just a NULL check
 */
static inline void increment_use_count_for_variable(three_addr_var_t* variable){
	//Skip if it's NULL
	if(variable == NULL){
		return;
	}

	//Bump it up by ID
	increment_use_count(&use_count_tracker, variable->variable_id);
}


/**
 * Helper function that does any needed checks before lowering the count. As of right
 * now it's just a NULL check
 */
static inline void decrement_use_count_for_variable(three_addr_var_t* variable){
	//Skip if it's NULL
	if(variable == NULL){
		return;
	}

	//Bump it up by ID
	decrement_use_count(&use_count_tracker, variable->variable_id);
}


/**
 * Increment the use counts for all initializer members. Remember that initializers can have
 * sub-initializers as members, so this rule will work recursively
 */
static void increment_use_counts_for_intializer_members(three_addr_initializer_t* initializer){
	//Skip if it's NULL(very common)
	if(initializer == NULL){
		return;
	}

	//Run through all members in the initializer and dispatch appropriately
	for(int32_t i = 0; i < initializer->results.results_current_index; i++){
		initializer_result_t* result = get_intializer_result_at_index(initializer, i);

		switch(result->result_type){
			case INITIALIZER_RESULT_TYPE_VARIABLE:
				increment_use_count(&use_count_tracker, result->value.variable_value->variable_id);
				break;
			case INITIALIZER_RESULT_TYPE_SUB_INITIALIZER:
				increment_use_counts_for_intializer_members(result->value.initializer_value);
				break;

			//Constants do not have this use count concept
			case INITIALIZER_RESULT_TYPE_CONSTANT:
				break;
		}
	}
}


/**
 * Wrapper around the get use count by ID function. Grabs the use count for any
 * given variable so long as it isn't NULL. If it is NULL we return -1
 */
static inline int32_t get_use_count_for_variable(three_addr_var_t* variable){
	if(variable == NULL){
		return NEVER_SET;
	}

	//Let the main function do the rest
	return get_use_count_by_id(&use_count_tracker, variable->variable_id);
}


/**
 * Determine the number of parameters that do not count as elaborative. This will not
 * include any return by copy variables
 */
static inline int32_t get_non_elaborative_parameter_count(function_type_t* function_type){
	//Get the initial count here
	int32_t count = function_type->function_parameters.current_index;

	//Count is more than 0 - we need to check for elaborative params and update the count
	if(count != 0){
		//Extract the type at the very last index
		generic_type_t* parameter_type = dynamic_array_get_from_back(&(function_type->function_parameters));

		//Bump the count down by one if this is the case
		if(parameter_type->type_class == TYPE_CLASS_ELABORATIVE){
			count--;
		}
	}

	return count;
}


/**
 * In order 
 *
 * NOTE: this function will return the parameter assignment expression that has the return by copy region as
 * the source. In the event of return region forwarding, this will be replaced with the forwarded region
 */
static inline instruction_t* handle_return_by_copy_parameter(instruction_t* call_statement, generic_type_t* return_type, int32_t* gp_parameter_order){
	u_int32_t line_number = call_statement->line_number;

	/**
	 * Emit a fresh memory address variable using the symtab variable from the 
	 * function call statement itself
	 */
	three_addr_var_t* return_by_copy_region_address = emit_memory_address_var(call_statement->call_storage.return_by_copy_variable);

	/**
	 * Create a temp var that will actually represent the region
	 * address being assigned to %RDI. It will need a GP parameter
	 * order of 1. Following adding the GP parameter order in we'll
	 * bump it up by 1 as well
	 */
	three_addr_var_t* region_variable = emit_temp_var(return_type);
	region_variable->class_relative_parameter_order = *gp_parameter_order;
	(*gp_parameter_order)++;

	//Emit the assignment and add it before the call statement
	instruction_t* parameter_assignment = emit_assignment_instruction(region_variable, return_by_copy_region_address, line_number);
	insert_instruction_before_given(parameter_assignment, call_statement);

	/**
	 * The region variable goes into the parameter array
	 */
	dynamic_array_add(&(call_statement->parameters.function_call_parameters), region_variable);

	/**
	 * Give back the parameter assignment that has the return region memory address
	 */
	return parameter_assignment;
}


/**
 * Search the given block for the memory copy statement whose *SOURCE* is a BASE_ADDRESS_ONLY expression
 * where the source memory address var resides in the first address operand. If we fail to find the
 * copy in this block, we will search all of this block's successors recursively.
 *
 * The algorithm to do this is described below, and is pretty simple in its execution
 *
 * Algorithm find_rrf_copy(block, search_start, searching_for_var):
 * 	 if block is visited:
 * 	 	return NULL
 *
 * 	 flag block as visited
 *
 * 	 cursor <- search_start
 * 	 while search_start is not NULL:
 * 	 	if cursor is memory copy AND memory copy source is searching for var:
 * 	 		return cursor
 * 	 	else:
 * 	 		advance the cursor
 *
 * 	 for each successor s of block:
 * 	 	result <- find_rrf_copy(block, block's first statement, searching_for_var)
 * 	 	if result is not NULL:
 * 	 		return result
 *
 * 	 return NULL
 *
 * NOTE: this is a recursive function
 */
static instruction_t* search_for_rrf_result_copy_in_block(basic_block_t* block, instruction_t* search_start, three_addr_var_t* source_memory_address_var){
	/**
	 * Already been here before so get out
	 */
	if(block->visited == TRUE){
		return NULL;
	}

	/**
	 * Flag this as visited for the next go around
	 */
	block->visited = TRUE;

	/**
	 * Run through every single statement inside of the block, searching for a memory
	 * copy statement whose source addressing mode is BASE_ADDRESS_ONLY and whose address
	 * operand 1 is identical to the source memory address var
	 */
	instruction_t* cursor = search_start;
	while(cursor != NULL){
		if(cursor->statement_type == THREE_ADDR_CODE_MEMORY_COPY_STATEMENT 
			&& cursor->operands.oir.source_address_expression.addressing_mode == ADDRESSING_MODE_BASE_ADDRESS_ONLY
			&& variables_equal_no_ssa(cursor->operands.oir.source_address_expression.address_operand1, source_memory_address_var) == TRUE){
			return cursor;
		}

		cursor = cursor->next_statement;
	}

	/**
	 * If we get here then we found nothing in this block. We'll need to work
	 * our way through all of it's descendants recursively until we do find
	 * something
	 *
	 * NOTE: by the time we're here, we know that all edges are real edges, so we
	 * don't need to filter by synthetic edges
	 */
	for(int32_t i = 0; i < block->successors.current_index; i++){
		/**
		 * Get the successor out and recursively search it and all of its successors. This 
		 * ends up being a depth-first search, which is what we want. It is most likely that
		 * the final result copy will be in a distant successor as opposed to an immediate one.
		 *
		 * If we do find something, return it and propogate it up the chain
		 */
		basic_block_t* successor = get_edge_at_index(&(block->successors), i)->block;
		instruction_t* result = search_for_rrf_result_copy_in_block(successor, successor->leader_statement, source_memory_address_var);

		//Send the result up the chain
		if(result != NULL){
			return result;
		}
	}

	/**
	 * This block and all of it's descendants had nothing, so we return NULL
	 */
	return NULL;
}


/**
 * Search all blocks for the return region forwarding "result copy". This is the final memory copy where
 * the source is the return by copy region and the destination is some other stack local region. We are after
 * this 
 */
static inline instruction_t* find_rrf_result_copy(instruction_t* call_statement, three_addr_var_t* return_region_memory_address_var){
	/**
	 * Extract the block that the call statement begins in, the function that
	 * we're in, and the set of all function blocks first
	 */
	basic_block_t* starting_block = call_statement->block_contained_in;
	symtab_function_record_t* function_contained_in = starting_block->function_defined_in;
	dynamic_array_t* function_blocks = &(function_contained_in->function_blocks);

	/**
	 * Reset the visited status for this function before we begin our search
	 */
	reset_visited_status_for_function(function_blocks);

	/**
	 * We will let the recursive helper search for the RRF result copy, starting at the current
	 * block at the current call statement and working our way down. Remember, we are looking
	 * for the one and only memory copy statement that will have the return region address var
	 * as the *SOURCE*
	 *
	 * If this is NULL, then something has gone seriously wrong. The compiler should never allow
	 * a situation like that to happen, so we panic
	 */
	instruction_t* rrf_result_copy = search_for_rrf_result_copy_in_block(starting_block, call_statement->next_statement, return_region_memory_address_var);
	if(rrf_result_copy == NULL){
		trigger_ice_panic("Return region forwarding failed to find the final memory copy for the return region");
	}

	/**
	 * Give back what we found
	 */
	return rrf_result_copy;
}


/**
 * Replace all memory address variables that reference the same region as the "replaced" region variable with the
 * new addressing mode expression. This new addressing mode expression will be placed directly before the original
 * instruction as a LEA, and the reference inside of the initializer will be replaced with the result of the lea
 *
 * NOTE: this is a recursive function
 */
static void replace_all_references_in_initializer_with_address_expression(instruction_t* instruction, three_addr_initializer_t* initializer, three_addr_var_t* replaced_region_variable,
																			addressing_operands_t* replacement_address_expression){
	/**
	 * Run through every single initializer result in this given initializer
	 */
	for(int32_t i = 0; i < initializer->results.results_current_index; i++){
		/**
		 * Extract the initializer result and process based on the result type
		 */
		initializer_result_t* result = get_intializer_result_at_index(initializer, i);
		switch(result->result_type){
			/**
			 * For a sub initializer we will recursively invoke this function again
			 * to search all of its contents for the memory address to replace
			 */
			case INITIALIZER_RESULT_TYPE_SUB_INITIALIZER: {
				three_addr_initializer_t* result_initializer = result->value.initializer_value;	
				replace_all_references_in_initializer_with_address_expression(instruction, result_initializer, replaced_region_variable, replacement_address_expression);
				break;
			}

			/**
			 * If a variable matches the given memory address variable to replace, we will need to emit an OIR lea
			 * instruction with the address operands given, and then replace the reference to the old variable
			 * with the new lea result variable
			 */
			case INITIALIZER_RESULT_TYPE_VARIABLE: {
				if(variables_equal_no_ssa(result->value.variable_value, replaced_region_variable) == TRUE){
					/**
					 * First emit a complete clone of these operands to avoid any shared pointer bugs
					 */
					addressing_operands_t cloned_operands = INITIALIZE_NULL_ADDRESS_OPERANDS;
					clone_addressing_operands_into_given(&cloned_operands, replacement_address_expression);

					/**
					 * Now generate the lea, place it before the original instruction, and replace
					 * the old memory address variable with the lea result variable
					 */
					three_addr_var_t* lea_result = emit_temp_var(result->value.variable_value->type);
					instruction_t* lea_stmt = generate_OIR_lea_from_addressing_operands(&cloned_operands, lea_result);
					insert_instruction_before_given(lea_stmt, instruction);
					result->value.variable_value = lea_result;
				}

				break;
		  	}

			/**
			 * Constants are irrelevant so skip
			 */
			case INITIALIZER_RESULT_TYPE_CONSTANT: {
				break;
		  	}
		}
	}
}


/**
 * Replace all memory address variables that reference the same region as the "replaced" region variable with
 * the new addressing mode expression. This new addressing mode expression will be placed directly before the
 * original call instruction and the reference in the parameter result array will be replaced. We will also
 * invoke the reference replacer for initializers in the event that we have an initializer parameter result
 */
static inline void replace_references_in_parameter_results_with_address_expression(instruction_t* instruction, three_addr_var_t* replaced_region_variable,
																					addressing_operands_t* replacement_address_expression){
	/**
	 * Run through all of our results
	 */
	for(int32_t i = 0; i < instruction->call_storage.parameter_results.current_index; i++){

		parameter_result_t* parameter_result = get_result_at_index(&(instruction->call_storage.parameter_results), i);
		switch(parameter_result->result_type){
			/**
			 * For an initialzier, we will need to invoke the recursive helper to search and replace for us. Initializers
			 * can have a recursive structure, so searching inside of this function will not suffice
			 */
			case PARAM_RESULT_TYPE_INITIALIZER: {
				three_addr_initializer_t* initializer = parameter_result->param_result.initializer_result;
				replace_all_references_in_initializer_with_address_expression(instruction, initializer, replaced_region_variable, replacement_address_expression);
				break;
			}

			/**
			 * If we find a variable that is equal, we will generate an OIR lea expression and replace that variable
			 * with it's result
			 */
			case PARAM_RESULT_TYPE_VAR: {
				if(variables_equal_no_ssa(replaced_region_variable, parameter_result->param_result.variable_result) == TRUE){
					/**
					 * First get a fresh clone of these operands to avoid any shared pointer issues
					 */
					addressing_operands_t cloned_operands = INITIALIZE_NULL_ADDRESS_OPERANDS;
					clone_addressing_operands_into_given(&cloned_operands, replacement_address_expression);

					/**
					 * Create a new temp var using the original variable's type, generate and insert the lea, and
					 * then replace the original variable reference with the new result var
					 */
					three_addr_var_t* new_result_var = emit_temp_var(parameter_result->param_result.variable_result->type);
					instruction_t* lea_stmt = generate_OIR_lea_from_addressing_operands(&cloned_operands, new_result_var);
					insert_instruction_before_given(lea_stmt, instruction);
					parameter_result->param_result.variable_result = new_result_var;
				}

				break;
			}

			/**
			 * Constants are irrelevant
			 */
			case PARAM_RESULT_TYPE_CONST:{
				break;
			}
		}
	}
}


/**
 * With the given instruction, replace any reference to the "replaced" region variable inside of its operands with
 * the replacement address expression. Note that it is an expression, *NOT* just another memory address variable. Ollie's
 * RRF model allows for address expressions to be forwarded. Because of this, we'll usually need to emit a lea directly
 * before the instruction representing the address expression, and then replace the replaced region variable with that
 * lea's result variable
 */
static inline void replace_reference_with_address_expression(instruction_t* instruction, three_addr_var_t* replaced_region_variable,
																addressing_operands_t* replacement_address_expression){
	/**
	 * Case 1: the return region variable is equal to the first operand. We will emit a lea statement
	 * using the replacement expression and replace operand1 with the result of the lea. Future 
	 * simplifier steps will compress them as needed
	 */
	if(variables_equal_no_ssa(instruction->operands.oir.operand1, replaced_region_variable) == TRUE){
		/**
		 * First create a complete clone of the replacement operands to use
		 */
		addressing_operands_t cloned_operands = INITIALIZE_NULL_ADDRESS_OPERANDS;
		clone_addressing_operands_into_given(&cloned_operands, replacement_address_expression);

		/**
		 * Create a brand new assignee, emit a lea using the old operand1 and the addressing operands
		 * and insert it before our given instruction, then replace the old operand1 with our new temp
		 * assignee
		 */
		three_addr_var_t* new_assignee = emit_temp_var(instruction->operands.oir.operand1->type);
		instruction_t* lea_statement = generate_OIR_lea_from_addressing_operands(&cloned_operands, new_assignee);
		insert_instruction_before_given(lea_statement, instruction);
		instruction->operands.oir.operand1 = new_assignee;
	}

	/**
	 * Case 2: the return region variable is equal to the first address operand in the SOURCE addressing
	 * mode expression. We will emit a lea statement using the replacement expression and replace
	 * address_operand1 with the result of the lea. Future simplifier steps will compress them as needed
	 */
	if(variables_equal_no_ssa(instruction->operands.oir.source_address_expression.address_operand1, replaced_region_variable) == TRUE){
		/**
		 * First create a complete clone of the replacement operands to use
		 */
		addressing_operands_t cloned_operands = INITIALIZE_NULL_ADDRESS_OPERANDS;
		clone_addressing_operands_into_given(&cloned_operands, replacement_address_expression);

		/**
		 * Create a brand new assignee, emit a lea using the old address_operand1 and the addressing operands
		 * and insert it before our given instruction, then replace the old address_operand1 with our new temp
		 * assignee
		 */
		three_addr_var_t* new_assignee = emit_temp_var(instruction->operands.oir.source_address_expression.address_operand1->type);
		instruction_t* lea_statement = generate_OIR_lea_from_addressing_operands(&cloned_operands, new_assignee);
		insert_instruction_before_given(lea_statement, instruction);
		instruction->operands.oir.source_address_expression.address_operand1 = new_assignee;
	}

	/**
	 * Case 3: the return region variable is equal to the first address operand in the DEST addressing
	 * mode expression. We will emit a lea statement using the replacement expression and replace
	 * address_operand1 with the result of the lea. Future simplifier steps will compress them as needed
	 */
	if(variables_equal_no_ssa(instruction->operands.oir.destination_address_expression.address_operand1, replaced_region_variable) == TRUE){
		/**
		 * First create a complete clone of the replacement operands to use
		 */
		addressing_operands_t cloned_operands = INITIALIZE_NULL_ADDRESS_OPERANDS;
		clone_addressing_operands_into_given(&cloned_operands, replacement_address_expression);

		/**
		 * Create a brand new assignee, emit a lea using the old address_operand1 and the addressing operands
		 * and insert it before our given instruction, then replace the old address_operand1 with our new temp
		 * assignee
		 */
		three_addr_var_t* new_assignee = emit_temp_var(instruction->operands.oir.destination_address_expression.address_operand1->type);
		instruction_t* lea_statement = generate_OIR_lea_from_addressing_operands(&cloned_operands, new_assignee);
		insert_instruction_before_given(lea_statement, instruction);
		instruction->operands.oir.destination_address_expression.address_operand1 = new_assignee;
	}

	/**
	 * Case 4: the return region variable may be found as a parameter inside of a function call. We will let our
	 * specialized helper search any/all function parameters and perform the replacement as needed
	 */
	replace_references_in_parameter_results_with_address_expression(instruction, replaced_region_variable, replacement_address_expression);
	
	/**
	 * Case 5: if we have an initializer operand, we need to recursively search through it and perform replacements as
	 * we see fit
	 */
	if(instruction->operands.oir.initializer_operand != NULL){
		replace_all_references_in_initializer_with_address_expression(instruction, instruction->operands.oir.initializer_operand, replaced_region_variable, replacement_address_expression);
	}
}


/**
 * Run through a block and replace all references to the "replaced" memory address that was eliminated by RRF with the
 * new replacement address expression. Once all values in this block have been replaced, we will recursively go through
 * all of this block's successor and do the same. We traverse the function CFG this way because we know for a fact that nothing
 * before the function call could possibly reference the return by copy region.
 *
 * NOTE: this function is recursive
 */
static void replace_all_references_in_block(basic_block_t* block, instruction_t* starting_instruction, three_addr_var_t* replaced_region_variable,
											addressing_operands_t* replacement_address_expression){
	/**
	 * We've already been here so leave
	 */
	if(block->visited == TRUE){
		return;
	}

	/**
	 * Flag as visited
	 */
	block->visited = TRUE;

	/**
	 * Run through every single instruction starting at our designated beginning in this block
	 * and invoke the helper to replace any/all references to the replaced region variable with
	 * the new replacement addressing expression
	 */
	instruction_t* cursor = starting_instruction;
	while(cursor != NULL){
		replace_reference_with_address_expression(cursor, replaced_region_variable, replacement_address_expression);
		cursor = cursor->next_statement;
	}

	/**
	 * Run through all of this block's successors and perform the exact same replacement with them
	 *
	 * NOTE: by the time we get here, we know that all edges are real edges, so we do not need to
	 * worry about fitlering virtual edges out
	 */
	for(int32_t i = 0; i < block->successors.current_index; i++){
		basic_block_t* successor = get_edge_at_index(&(block->successors), i)->block;
		replace_all_references_in_block(successor, successor->leader_statement, replaced_region_variable, replacement_address_expression);
	}
}


/**
 * Since we are planning on completely removing the "replaced region variable" as part of RRf, we need to go through
 * and replace all references to it that arise with the replace address expression. Note that this is an addressing
 * expression, *NOT* just a simple memory address. The Ollie compiler supports return region forwarding even for complex
 * regions, so we need to "replace" our old memory address variable with the entire replacement expression
 */
static inline void replace_all_memory_region_references_with_addressing_expression(instruction_t* call_statement, three_addr_var_t* replaced_region_variable,
																					addressing_operands_t* replacement_address_expression){
	/**
	 * Extract the block that the call statement begins in, the function that
	 * we're in, and the set of all function blocks first
	 */
	basic_block_t* starting_block = call_statement->block_contained_in;
	symtab_function_record_t* function_contained_in = starting_block->function_defined_in;
	dynamic_array_t* function_blocks = &(function_contained_in->function_blocks);

	/**
	 * Wipe the visited status for this function clean first
	 */
	reset_visited_status_for_function(function_blocks);

	/**
	 * Seed our replacement run with the block that the call statement is in and start searching
	 * immediately after the call statement. This recursive call will handle every successor of
	 * the starting block as well
	 */
	replace_all_references_in_block(starting_block, call_statement->next_statement, replaced_region_variable, replacement_address_expression);
}


/**
 * Take a function call that is explicitly eligible for return region forwarding and perform the RRF here.
 * This function takes as parameters the original call statement and the original parameter assignment for the
 * return region memory address.
 * 
 * This involves four steps:
 * 	1.) search all descendants of the call block to find the region where we memory copy from the return-by-copy
 * 		region over into a new region(return by copy region is the source)
 * 	2.) Delete the final memory copy from the return by copy region over to the new region
 * 	3.) Replace the original parameter assignment with the return region with the new forwarded address expression
 * 	3.) Replace all other references to the original return by copy region with the new return by copy address expression(NOT just a region)
 * 	5.) Delete the original return by copy region from the stack
 *
 * 	Below is an example:
 * 	^t30_1 <- initialize memory region <--- original ret by copy region
 * 	t43 <- MEM<^t30_1>
 * 	t29, t32 <- call return_by_copy_with_errors(t43) <--- other parameters haven't been added yet
 * 	t33 <- t32
 * 	t37 <- t33 > 2
 * 	cbranch_a .L17 else .L13
 *
 * 	.section .rodata
 * 		.align 8
 * 	.JT1:
 * 		.quad	.L14
 * 		.quad	.L17
 * 		.quad	.L16
 *
 * .L13:
 * 	jmp *.JT1(, t33 ,8)
 *
 * .L17:
 * 	memory copy 40 bytes (MEM<^t30_1>) <- (MEM<null_struct_1>)
 * 	jmp .L14
 *
 * .L16:
 * memory copy 40 bytes (MEM<^t30_1>) <- (MEM<null_struct_1>)
 * jmp .L14
 *
 * .L14:
 *  memory copy 40 bytes 32(MEM<ret_val1_1>) <- (MEM<^t30_1>) <--- the addressing region we're going to is 32(MEM<ret_val_1)
 *  load t38 <- 4(MEM<ret_val1_1>)
 *  ret t38 
 *
 * We will turn this into:
 * 	t43 <- LEA 32(MEM<Ret_val_1>)
 * 	t29, t32 <- call return_by_copy_with_errors(t43) <--- other parameters haven't been added yet
 * 	t33 <- t32
 * 	t37 <- t33 > 2
 * 	cbranch_a .L17 else .L13
 *
 * 	.section .rodata
 * 		.align 8
 * 	.JT1:
 * 		.quad	.L14
 * 		.quad	.L17
 * 		.quad	.L16
 *
 * .L13:
 * 	jmp *.JT1(, t33 ,8)
 *
 * .L17:
 * 	memory copy 40 bytes 32(MEM<ret_val_1>) <- (MEM<null_struct_1>) <-- replaced with DEST addressing expression
 * 	jmp .L14
 *
 * .L16:
 * memory copy 40 bytes 32(MEM<ret_val_1>) <- (MEM<null_struct_1>) <-- replaced with DEST addressing expression
 * jmp .L14
 *
 * .L14:
 *  load t38 <- 4(MEM<ret_val1_1>)
 *  ret t38 
 * 	
 * After this occurs, subsequent calls to simplify and mark and sweep in the simplifier process will remove any now-orphaned
 * code that came as a part of this
 */
static inline void handle_return_region_forwarding(instruction_t* call_statement, instruction_t* return_region_parameter_assignment){
	/**
	 * Get the block contained in and the function contained in for reference
	 */
	basic_block_t* block_contained_in = call_statement->block_contained_in;
	symtab_function_record_t* function_contained_in = block_contained_in->function_defined_in;

	/**
	 * The original return region address always comes from the parameter assignment's source
	 */
	three_addr_var_t* return_region_memory_address = return_region_parameter_assignment->operands.oir.operand1;

	/**
	 * Step 1: use the helper function to search through and find the final memory copy 
	 * from the return region address into what will be our forwarded return region. We'll
	 * grab a reference to the forwarded return region here as well
	 */
	instruction_t* rrf_memory_copy = find_rrf_result_copy(call_statement, return_region_memory_address);
	addressing_operands_t* forwarded_return_region = &(rrf_memory_copy->operands.oir.destination_address_expression);

	/**
	 * Step 2: this memory copy statement is now entirely useless. We're going to delete it from the 
	 * block to avoid accidentally reprocessing it down the road
	 *
	 * Remember that delete_statement just unlinks it in the block, no memory is released so all of
	 * the data in here it still safe to use
	 */
	delete_statement(rrf_memory_copy);

	/**
	 * Step 3: now that we have the region that we want to forward in our hand, we can replace the original
	 * parameter assignment with an assignment to that variable. We will generate a LEA statement for
	 * this purpose. Before doing this, we need to emit a complete clone of the forwarded region to
	 * ensure that there is no accidental shared pointers
	 */
	addressing_operands_t forwarded_return_region_clone = INITIALIZE_NULL_ADDRESS_OPERANDS;
	clone_addressing_operands_into_given(&forwarded_return_region_clone, forwarded_return_region);

	/**
	 * Emit the parameter assignment lea, insert it before our given parameter assignment, then
	 * delete the given parameter assignment
	 */
	instruction_t* parameter_assignment_lea = generate_OIR_lea_from_addressing_operands(&forwarded_return_region_clone, 
																						return_region_parameter_assignment->operands.oir.assignee);
	insert_instruction_before_given(parameter_assignment_lea, return_region_parameter_assignment);
	delete_statement(return_region_parameter_assignment);

	/**
	 * Step 4: replace every other memory address variable or regular variable that mentions the original
	 * return by copy variable with the addressing expression that we have for the new return region that
	 * we're forwarding. 
	 */
	replace_all_memory_region_references_with_addressing_expression(call_statement, return_region_memory_address, forwarded_return_region);

	/**
	 * Step 5: the old return by copy region is now useless. Remove it from the function's local stack
	 */
	remove_region_from_stack(&(function_contained_in->local_stack), return_region_memory_address->associated_memory_region.stack_region);
}


/**
 * We are passing to this memory region parameter via an initializer. Since this is the case, we will need to create
 * a memory region for this type and emit the proper initializations into it
 */
static inline void store_pass_by_initializer_parameter(instruction_t* call_statement, generic_type_t* parameter_type, parameter_result_t* initializer_result){
	//Extract this to have it on hand
	three_addr_initializer_t* result_initializer = initializer_result->param_result.initializer_result;

	//Create the pass-by-initializer region and create a memory address variable for it
	stack_region_t* pass_by_initializer_region = create_stack_region_for_type(&(call_statement->call_storage.stack_parameter_area), parameter_type); 
	three_addr_var_t* pass_by_initializer_memory_address = emit_memory_address_temp_var(parameter_type, pass_by_initializer_region);

	//Emit the initializer and insert it right before the call instruction
	instruction_t* initializer_instruction = emit_initialization_instruction(pass_by_initializer_memory_address, result_initializer, call_statement->line_number);
	insert_instruction_before_given(initializer_instruction, call_statement);
}


/**
 * If we have a struct or union type, we automatically will be passing it by copy.
 * This means that it is treated entirely separate from the way in which we handle
 * regular parameters which is why we have this separate rule for it
 */
static inline void store_pass_by_copy_parameter(instruction_t* call_statement, generic_type_t* parameter_type, parameter_result_t* result){
	//This should always be a variable if we're copying
	three_addr_var_t* copying_from_var = result->param_result.variable_result;

	/**
	 * Let's now create the parameter stack region for this parameter to be copied
	 * into. We'll allocate a memory address temp var for it as well
	 */
	stack_region_t* pass_by_copy_region = create_stack_region_for_type(&(call_statement->call_storage.stack_parameter_area), parameter_type);
	three_addr_var_t* pass_by_copy_memory_address = emit_memory_address_temp_var(parameter_type, pass_by_copy_region);

	/**
	 * Now create a memory copy statement going into this region. Note that we do not add this
	 * to the function parameters, the stack region that we're building should sync up with
	 * what the function we're calling has on hand locally
	 */
	instruction_t* copy_instruction = emit_memory_copy_instruction_base_address_only(pass_by_copy_memory_address, copying_from_var, parameter_type->type_size, call_statement->line_number);
	insert_instruction_before_given(copy_instruction, call_statement);
}


/**
 * Handle the storage of a general purpose register type parameter and everything that comes with it. This rule will
 * automatically decide whether or not a parameter needs to be stored on the stack based on the parameter order
 */
static inline void store_gp_parameter(instruction_t* call_statement, generic_type_t* parameter_type, parameter_result_t* result, int32_t* gp_parameter_order){
	/**
	 * If we are at or under the max number of GP register passed parameters
	 * we are not going to need a stack allocation in the parameter call stack.
	 * However if we are above this we are going to need an allocation to make
	 * things work
	 */
	if(*gp_parameter_order <= MAX_GP_REGISTER_PASSED_PARAMS){
		//Emit a result variable of this parameter's type and give it the parameter order
		three_addr_var_t* parameter_variable = emit_temp_var(parameter_type);
		parameter_variable->class_relative_parameter_order = *gp_parameter_order;

		//Handle a constant or variable result type
		switch(result->result_type){
			case PARAM_RESULT_TYPE_VAR: {
				//Extract the result
				three_addr_var_t* result_var = result->param_result.variable_result;

				//Emit the assignment and insert it before the call statement
				instruction_t* param_assignment = emit_assignment_instruction(parameter_variable, result_var, call_statement->line_number); 
				insert_instruction_before_given(param_assignment, call_statement);
				break;
			}

			case PARAM_RESULT_TYPE_CONST:{
				//Extract the result constant
				three_addr_const_t* result_const = result->param_result.constant_result;

				//Emit the assignment and insert it before the call statement
				instruction_t* param_assignment = emit_assignment_with_const_instruction(parameter_variable, result_const, call_statement->line_number); 
				insert_instruction_before_given(param_assignment, call_statement);
				break;
			}

			//Control flow should never allow this to occur
			case PARAM_RESULT_TYPE_INITIALIZER:{
				trigger_ice_panic("Initializer result type reached in impossible path");
				break;
			}
		}

		//Once done we can add this to the list of parameters
		dynamic_array_add(&(call_statement->parameters.function_call_parameters), parameter_variable);

	} else {
		/**
		 * Because we always pass array types by reference, we don't want to give the
		 * illusion that the size is huge when in reality it's just a pointer. We'll
		 * trick the type system into thinking we're a pointer in this special case
		 */
		if(parameter_type->type_class == TYPE_CLASS_ARRAY){
			parameter_type = convert_array_type_to_equivalent_pointer(parameter_type);
		}

		//Create a stack region for this type and get a variable for it
		stack_region_t* parameter_region = create_stack_region_for_type(&(call_statement->call_storage.stack_parameter_area), parameter_type);
		three_addr_var_t* stack_region_address = emit_memory_address_temp_var(parameter_type, parameter_region);

		switch(result->result_type){
			case PARAM_RESULT_TYPE_VAR: {
				//Extract the result
				three_addr_var_t* result_var = result->param_result.variable_result;

				/**
				 * Store this parameter result into the allocated region for it. Note we will
				 * not be adding this to the list of parameters in the call itself because
				 * it's stored in the stack
				 */
				instruction_t* store_statement = emit_store_base_address_only(stack_region_address, result_var, parameter_type, call_statement->line_number);
				insert_instruction_before_given(store_statement, call_statement);
				break;
			}

			case PARAM_RESULT_TYPE_CONST:{
				//Extract the result constant
				three_addr_const_t* result_const = result->param_result.constant_result;

				/**
				 * Store this parameter result into the allocated region for it. Note we will
				 * not be adding this to the list of parameters in the call itself because
				 * it's stored in the stack
				 */
				instruction_t* store_statement = emit_constant_store_base_address_only(stack_region_address, result_const, parameter_type, call_statement->line_number);
				insert_instruction_before_given(store_statement, call_statement);
				break;
			}

			//Control flow should never allow this to occur
			case PARAM_RESULT_TYPE_INITIALIZER:{
				trigger_ice_panic("Initializer result type reached in impossible path");
				break;
			}
		}
	}

	//Bump up the general purpose parameter order index
	(*gp_parameter_order)++;
}


/**
 * Handle the storage of an SSE register type parameter and everything that comes with it. This rule will
 * automatically decide whether or not a parameter needs to be stored on the stack based on the parameter order
 */
static inline void store_sse_parameter(instruction_t* call_statement, generic_type_t* parameter_type, parameter_result_t* result, int32_t* sse_parameter_order){
	/**
	 * If we are at or under the max number of SSE register passed parameters
	 * we are not going to need a stack allocation in the parameter call stack.
	 * However if we are above this we are going to need an allocation to make
	 * things work
	 */
	if(*sse_parameter_order <= MAX_SSE_REGISTER_PASSED_PARAMS){
		//Emit a result variable of this parameter's type and give it the parameter order
		three_addr_var_t* parameter_variable = emit_temp_var(parameter_type);
		parameter_variable->class_relative_parameter_order = *sse_parameter_order;

		//Handle a constant or variable result type
		switch(result->result_type){
			case PARAM_RESULT_TYPE_VAR: {
				//Extract the result
				three_addr_var_t* result_var = result->param_result.variable_result;

				//Emit the assignment and insert it before the call statement
				instruction_t* param_assignment = emit_assignment_instruction(parameter_variable, result_var, call_statement->line_number); 
				insert_instruction_before_given(param_assignment, call_statement);
				break;
			}

			case PARAM_RESULT_TYPE_CONST:{
				//Extract the result constant
				three_addr_const_t* result_const = result->param_result.constant_result;

				//Emit the assignment and insert it before the call statement
				instruction_t* param_assignment = emit_assignment_with_const_instruction(parameter_variable, result_const, call_statement->line_number); 
				insert_instruction_before_given(param_assignment, call_statement);
				break;
			}

			//Control flow should never allow this to occur
			case PARAM_RESULT_TYPE_INITIALIZER:{
				trigger_ice_panic("Initializer result type reached in impossible path");
				break;
			}
		}

		//Once done we can add this to the list of parameters
		dynamic_array_add(&(call_statement->parameters.function_call_parameters), parameter_variable);

	} else {
		//Create a stack region for this type and get a variable for it
		stack_region_t* parameter_region = create_stack_region_for_type(&(call_statement->call_storage.stack_parameter_area), parameter_type);
		three_addr_var_t* stack_region_address = emit_memory_address_temp_var(parameter_type, parameter_region);

		switch(result->result_type){
			case PARAM_RESULT_TYPE_VAR: {
				//Extract the result
				three_addr_var_t* result_var = result->param_result.variable_result;

				/**
				 * Store this parameter result into the allocated region for it. Note we will
				 * not be adding this to the list of parameters in the call itself because
				 * it's stored in the stack
				 */
				instruction_t* store_statement = emit_store_base_address_only(stack_region_address, result_var, parameter_type, call_statement->line_number);
				insert_instruction_before_given(store_statement, call_statement);
				break;
			}

			case PARAM_RESULT_TYPE_CONST:{
				//Extract the result constant
				three_addr_const_t* result_const = result->param_result.constant_result;

				/**
				 * Store this parameter result into the allocated region for it. Note we will
				 * not be adding this to the list of parameters in the call itself because
				 * it's stored in the stack
				 */
				instruction_t* store_statement = emit_constant_store_base_address_only(stack_region_address, result_const, parameter_type, call_statement->line_number);
				insert_instruction_before_given(store_statement, call_statement);
				break;
			}

			//Control flow should never allow this to occur
			case PARAM_RESULT_TYPE_INITIALIZER:{
				trigger_ice_panic("Initializer result type reached in impossible path");
				break;
			}
		}
	}

	//Bump up the SSE parameter order index
	(*sse_parameter_order)++;
}


/**
 * Store an elaborative parameter result to the stack passed parameter region. We will have to create the region
 * for each parameter that we see. This rule takes care of memory copy parameters and regular parameter types
 */
static inline void store_elaborative_parameter_result(instruction_t* call_statement, generic_type_t* parameter_type, parameter_result_t* result){
	/**
	 * Most common - we are not passing by copy so we'll have to break done by either constant or
	 * variable result. There's no need to split along SSE/GP because we are always storing to
	 * the stack
	 */
	if(is_pass_by_copy_type(parameter_type) == FALSE && result->result_type != PARAM_RESULT_TYPE_INITIALIZER){
		//Allocate a fresh region for this and get a variable for it
		stack_region_t* storing_into_region = create_stack_region_for_type(&(call_statement->call_storage.stack_parameter_area), parameter_type);
		three_addr_var_t* region_variable = emit_memory_address_temp_var(parameter_type, storing_into_region);

		switch(result->result_type){
			case PARAM_RESULT_TYPE_VAR: {
				//Extract the result var
				three_addr_var_t* result_var = result->param_result.variable_result;

				//Emit and add the store for this variable parameter
				instruction_t* store_statement = emit_store_base_address_only(region_variable, result_var, parameter_type, call_statement->line_number);
				insert_instruction_before_given(store_statement, call_statement);
				break;
			}

			case PARAM_RESULT_TYPE_CONST: {
				three_addr_const_t* result_const = result->param_result.constant_result;

				//Emit and add the store for this variable parameter
				instruction_t* store_statement = emit_constant_store_base_address_only(region_variable, result_const, parameter_type, call_statement->line_number);
				insert_instruction_before_given(store_statement, call_statement);
				break;
			}

			//Control flow should never allow this to occur
			case PARAM_RESULT_TYPE_INITIALIZER:{
				trigger_ice_panic("Initializer result type reached in impossible path");
				break;
			}
		}

	/**
	 * Otherwise if we get here then we have an initializer parameter type. This
	 * is going to require us to create a memory region and "initialize" into it
	 */
	} else if(result->result_type == PARAM_RESULT_TYPE_INITIALIZER){
		//Extract for convenience
		three_addr_initializer_t* initializer = result->param_result.initializer_result;

		//Allocate a fresh region for this and get a variable for it
		stack_region_t* storing_into_region = create_stack_region_for_type(&(call_statement->call_storage.stack_parameter_area), parameter_type);
		three_addr_var_t* storing_into_region_address = emit_memory_address_temp_var(parameter_type, storing_into_region);
		
		//Emit and insert this right before the call statement
		instruction_t* initialization = emit_initialization_instruction(storing_into_region_address, initializer, call_statement->line_number);
		insert_instruction_before_given(initialization, call_statement);

	/**
	 * Otherwise we're going to need a full memory copy into the elaborative parameter region and not just
	 * a simple store. This behaves almost identically to regular pass by copy parameters
	 */
	} else {
		//Allocate a fresh region for this and get a variable for it
		stack_region_t* storing_into_region = create_stack_region_for_type(&(call_statement->call_storage.stack_parameter_area), parameter_type);
		three_addr_var_t* region_variable = emit_memory_address_temp_var(parameter_type, storing_into_region);

		//Unpack the parameter result - it will always be a variable
		three_addr_var_t* result_var = result->param_result.variable_result;

		//Create the memory copy and throw it in before the call statement
		instruction_t* memory_copy = emit_memory_copy_instruction_base_address_only(region_variable, result_var, parameter_type->type_size, call_statement->line_number);
		insert_instruction_before_given(memory_copy, call_statement);
	}
}


/**
 * Recursively go through all values in an initializer and add the adjustment amount to any variables that are
 * memory address variables
 *
 * NOTE: this is a recursive function
 */
static void adjust_memory_addresses_in_initializer(three_addr_initializer_t* initializer, int64_t adjustment_amount){
	for(int32_t i = 0; i < initializer->results.results_current_index; i++){
		initializer_result_t* result = get_intializer_result_at_index(initializer, i);

		switch(result->result_type){
			case INITIALIZER_RESULT_TYPE_CONSTANT:
				break;

			/**
			 * Recursively deal with all members in that subinitializer
			 */
			case INITIALIZER_RESULT_TYPE_SUB_INITIALIZER:
				adjust_memory_addresses_in_initializer(result->value.initializer_value, adjustment_amount);
				break;

			/**
			 * If we have a variable that is a memory address of any kind, we will need to adjust
			 * it after we emit the function call stack allocation statement
			 */
			case INITIALIZER_RESULT_TYPE_VARIABLE: {
				three_addr_var_t* result_variable = result->value.variable_value;

				if(is_memory_address_variable(result_variable) == TRUE){
					result_variable->memory_address_base_adjustment = adjustment_amount;
				}

				break;
		    }
		}
	}
}


/**
 * If we have memory addresses before stack allocations, we need to adjust the offset
 * of the source memory region because we've emitted new stack allocation statements
 * for it. Remember that memory address variables in OIR only tell us how far off the
 * stack to offset
 *
 * Say we have this in OIR where my_region is a local stack region:
 *
 * 	call x(MEM<my_region>)
 *
 * What happens if we decide that we need to pass my_region by copy? Well
 * then we'll have to allocate a stack region for that function parameter
 * passing like this during lowering:
 *
 * 	rsp - 16 <- allocate 16 bytes
 * 	memory_copy parameter_mem<t1> <- MEM<my_region>  <-- my_region's address is now off by 16 bytes
 * 	rsp + 16 <- deallocate 16 bytes
 *
 * Note how doing this will make the old memory address invalid because it's stack offset is
 * not accounting for the 16 bytes we just allocated. To fix this, we will crawl from the new
 * stack allocation down to the function call and add an adjustment amount totalling the size 
 * of the new stack allocation to every single source memory address variable to compensate. The
 * destination addresses are stack parameters, so they don't need to be fixed
 */
static inline void adjust_memory_addresses_after_stack_allocation(instruction_t* adjustment_start, instruction_t* adjustment_end,
																	int64_t adjustment_amount){

	/**
	 * Crawl through from the starting instruction to the ending instruction. We only care
	 * about memory addresses on the *SOURCE* side of any operation. Memory addresses on
	 * the destination side belong to the new stack allocation that we're adjusting for, so
	 * they do not need to be altered at all
	 */
	instruction_t* cursor = adjustment_start;
	while(cursor != adjustment_end){
		/**
		 * Case 1: we have a memory address variable in the first operand
		 */
		if(is_memory_address_variable(cursor->operands.oir.operand1) == TRUE){
			cursor->operands.oir.operand1->memory_address_base_adjustment = adjustment_amount;
		}

		/**
		 * Case 2: we have a memory address variable in the source addressing mode
		 * expression
		 */
		if(is_memory_address_variable(cursor->operands.oir.source_address_expression.address_operand1) == TRUE){
			cursor->operands.oir.source_address_expression.address_operand1->memory_address_base_adjustment = adjustment_amount;
		}

		/**
		 * Case 3: we have an initializer. In this case, we'll need to recrusively go through and
		 * check all sub-initializers for memory address variables
		 */
		if(cursor->operands.oir.initializer_operand != NULL){
			adjust_memory_addresses_in_initializer(cursor->operands.oir.initializer_operand, adjustment_amount);
		}

		cursor = cursor->next_statement;
	}
}


/**
 * Lower a function call statement into the lowest level of OIR that we have before we get to the
 * acutal instruction selection. This includes adding parameter copying, return by copy handling and
 * call stack management. One thing that we do not have to do is anything with error handling. That has
 * all been handled for us on the front end
 *
 * This overall lowerer has been split up into as atomic units of work as possible for tidyness, which is why
 * there are so many calls out to helper methods for each step. There are 5 main steps in total, they
 * are as follows:
 * 	1.) Create the function call stack region if appropriate
 * 	2.) Handle a return by copy parameter if one exists
 * 		2.5) Perform return region forwarding if applicable
 * 	3.) Handle any/all regular parameters(stack passed is included)
 * 	4.) Handle the elaborative parameter if one exists
 * 	5.) Allocate the function call stack region. If needed, adjust any memory addresses
 * 		used in the parameter storage to account for the extra offset made by said stack
 * 		allocation
 */
static void lower_function_call_statement(instruction_t* function_call){
	/**
	 * Extract the block that we're in and the statement directly
	 * before the function call for any insertions
	 */
	basic_block_t* block_contained_in = function_call->block_contained_in;
	instruction_t* before_call = function_call->previous_statement;

	/**
	 * Function parameter order counters *START AT 1*
	 */
	int32_t current_gp_parameter_order = 1;
	int32_t current_sse_paramter_order = 1;

	/**
	 * Maintain an index to the actual parameter type in the 
	 * function signature and the result index
	 */
	int32_t signature_params_index = 0;
	int32_t parameter_result_index = 0;

	/**
	 * We'll need the signature of the function that we're calling. This
	 * is derived from different areas based on type
	 */
	function_type_t* called_function_signature = NULL;
	if(function_call->statement_type == THREE_ADDR_CODE_FUNC_CALL){
		called_function_signature = function_call->call_storage.called_function->signature->internal_types.function_type;
	} else {
		called_function_signature = function_call->operands.oir.operand1->type->internal_types.function_type;
	}

	/**
	 * Get the total number of non-elaborative parameters and whether or not we have stack params
	 */
	int32_t non_elaborative_param_count = get_non_elaborative_parameter_count(called_function_signature);
	u_int8_t has_stack_params = called_function_signature->contains_stack_params;

	/**
	 * Functions that have more than one non-elaborative param *OR* return by copy
	 * almost certainly have parameters(it could be all pass by copy but that's not worth
	 * the hassle) so we can allocate now
	 */
	if(non_elaborative_param_count > 0 || called_function_signature->returns_by_copy == TRUE){
		function_call->parameters.function_call_parameters = dynamic_array_alloc();
	}

	/**
	 * Step 1: if we have a function that has stack parameters, it is up to us to allocate
	 * the stack data area for it now. We'll also grab a pointer to it for our convenience
	 */
	stack_data_area_t* stack_passed_param_region = &(function_call->call_storage.stack_parameter_area);
	if(called_function_signature->contains_stack_params == TRUE){
		stack_data_area_alloc(stack_passed_param_region, STACK_TYPE_TEMP_USE);
	}

	/**
	 * Step 2: if we have a return by copy paremeter, we will actually
	 * maintain that parameter inside of the callee's stack frame and
	 * just pass a reference to its memory address in as the very first
	 * GP parameter(in %rdi). As such, we need to handle this before we
	 * handle anything else
	 */
	if(called_function_signature->returns_by_copy == TRUE){
		/**
		 * Let the helper take care of this. It will return the created return region
		 * parameter assignment in the event that we need it for return region forwarding
		 */
		instruction_t* return_region_assignment = handle_return_by_copy_parameter(function_call,
																					called_function_signature->return_type,
								  													&current_gp_parameter_order);

		/**
		 * Step 2.5: If the given function call is eligible for RRF, we will now go through and
		 * perform said return region forwarding. A detailed explanation of this process
		 * can be found at the comment above the helper function
		 */
		if(function_call->call_storage.is_rrf_eligible == TRUE){
			handle_return_region_forwarding(function_call, return_region_assignment);
		}
	}

	/**
	 * Step 3: process the non-elaborative parameters at this stage. We will run
	 * through whatever our parameter result index is at until we hit the end of
	 * the non-elaborative parameter count
	 */
	for(; parameter_result_index < non_elaborative_param_count; parameter_result_index++, signature_params_index++){
		/**
		 * Extract the result at the result index and the type at the current parameter type index. 
		 * If all of our counting is correct then these should be lining up perfectly with result
		 * to desired type
		 */
		parameter_result_t* result = get_result_at_index(&(function_call->call_storage.parameter_results), parameter_result_index);
		generic_type_t* parameter_type = dynamic_array_get_at(&(called_function_signature->function_parameters), signature_params_index);

		/**
		 * We will split first by whether or not a type is pass by copy. If it's not
		 * pass-by-copy, then we'll need to further split along the lines of SSE
		 * vs. GP as they are entirely different register classes
		 *
		 * This branching is arranged in order of what should be most common. GP is
		 * most common, then comes SSE, and then pass by copy
		 */
		if(is_pass_by_copy_type(parameter_type) == FALSE && result->result_type != PARAM_RESULT_TYPE_INITIALIZER){
			if(IS_FLOATING_POINT(parameter_type) == FALSE){
				store_gp_parameter(function_call, parameter_type, result, &current_gp_parameter_order);
			} else {
				store_sse_parameter(function_call, parameter_type, result, &current_sse_paramter_order);
			}

		/**
		 * Otherwise if we get here then we have an initializer parameter type. This
		 * is going to require us to create a memory region and "initialize" into it
		 */
		} else if(result->result_type == PARAM_RESULT_TYPE_INITIALIZER){
			store_pass_by_initializer_parameter(function_call, parameter_type, result);

		/**
		 * Final option is that we have a pure pass by copy parameter that is not using any initialization
		 */
		} else {
			store_pass_by_copy_parameter(function_call, parameter_type, result);
		}
	}

	/**
	 * Step 4: If we have an elaborative parameter, it will *always* come after all of the
	 * regular ones. Note that we cannot just rely on whether or not we still
	 * have parameters to process elaborative stack params have a special hidden
	 * "paramcount" that always needs to be populated even if there are 0 parameters
	 */
	if(called_function_signature->contains_elaborative_stack_param == TRUE){
		generic_type_t* elaborative_type = dynamic_array_get_from_back(&(called_function_signature->function_parameters));
		generic_type_t* elaborated_type = elaborative_type->internal_types.elaborates;

		/**
		 * If we have an elaborated type that's really an array, we will convert it to be
		 * a pointer type because we do not pass arrays by copy. This conversion ensures
		 * that the actual sizes are correct
		 */
		if(elaborated_type->type_class == TYPE_CLASS_ARRAY){
			elaborated_type = elaborative_type->internal_values.elaborated_array_pointer_equivalent;
		}

		//The number is however many results we have left over. This is our "paramcount"
		int32_t elaborative_paramcount = function_call->call_storage.parameter_results.current_index - parameter_result_index;
		three_addr_const_t* paramcount_constant = emit_direct_integer_or_char_constant(elaborative_paramcount, i32);

		/**
		 * First we need to store the paramcount onto the stack. The paramcount is a 4 byte signed integer
		 * that stores how many elaborative params there are. Even if it's 0 we must store it
		 */
		stack_region_t* paramcount_region = create_stack_region_for_type(stack_passed_param_region, i32);
		three_addr_var_t* memory_var = emit_memory_address_temp_var(i32, paramcount_region);

		//Emit a store to get this into that region
		instruction_t* store_paramcount = emit_constant_store_base_address_only(memory_var, paramcount_constant, i32, function_call->line_number);
		insert_instruction_before_given(store_paramcount, function_call);

		/**
		 * Now run through the remaining parameter results and store them to the stack region
		 * after we've already added the paramcount
		 */
		for(; parameter_result_index < function_call->call_storage.parameter_results.current_index; parameter_result_index++){
			//Pass it along to the helper to process
			parameter_result_t* result = get_result_at_index(&(function_call->call_storage.parameter_results), parameter_result_index);
			store_elaborative_parameter_result(function_call, elaborated_type, result);
		}
	}

	/**
	 * Step 5: Let's now handle everything that we need to do with the stack(if we're touching it at all)
	 *
	 * If we have stack parameters, then we need to emit an allocation and deallocation statement. The
	 * allocation has to go before all of the parameter assignments, and the deallocation must go immediately
	 * after the function call
	 */
	if(has_stack_params == TRUE){
		//First thing we do is align it
		align_stack_data_area(stack_passed_param_region);

		/**
		 * Create the stack allocation for our stack passed parameter region
		 */
		three_addr_const_t* stack_allocation_constant = emit_direct_integer_or_char_constant(stack_passed_param_region->total_size, u64);
		instruction_t* stack_allocation = emit_stack_allocation_ir_statement(stack_allocation_constant);

		/**
		 * We need to insert this right *after* whatever came before our call statement. The
		 * two scenarios are:
		 * 	1.) before_call not null, just insert right after it
		 * 	2.) before_call is null, this was the first statement in the block, insert it *before* the leader
		 */
		if(before_call != NULL){
			insert_instruction_after_given(stack_allocation, before_call);
		} else {
			insert_instruction_before_given(stack_allocation, block_contained_in->leader_statement);
		}

		/**
		 * Now that we have our stack allocation, all of the source side memory addresses for our parameter
		 * assignment are now invalid. This is because we've shifted the stack pointer down by however big
		 * the stack passed parameter region is. To accomodate for this, we'll go through and add a 
		 * "memory address base adjustment" value equaling the total size of the stack passed parameter region
		 * to every single memory address variable on the source side of things
		 */
		adjust_memory_addresses_after_stack_allocation(stack_allocation, function_call, stack_passed_param_region->total_size);

		/**
		 * Emit and insert our stack deallocation statement - this always goes immediately after the call
		 */
		three_addr_const_t* stack_deallocation_constant = emit_direct_integer_or_char_constant(stack_passed_param_region->total_size, u64);
		instruction_t* stack_deallocation = emit_stack_deallocation_ir_statement(stack_deallocation_constant);
		insert_instruction_after_given(stack_deallocation, function_call);
	}

	/**
	 * Flag that this function call has been lowered. Once that flag is set, we will never
	 * look at the parameter results array again, so we can scrap it
	 */
	function_call->call_storage.has_been_lowered = TRUE;
	parameter_results_array_dealloc(&(function_call->call_storage.parameter_results));
}


/**
 * System call statements, like function statements, have a parameter result array
 * for their parameters that we will need to convert into a parameter array of only
 * variables. Unlke function calls though, we will not need to do anything with
 * stack parameters, error handling, returning by copy, or passing by copy. We will
 * only have variable and constant parameters to worry about
 */
static void lower_system_call_statement(instruction_t* system_call){
	/**
	 * Get out the line number and the parameter results
	 */
	parameter_results_array_t* parameter_results = &(system_call->call_storage.parameter_results);
	u_int32_t line_number = system_call->line_number;

	/**
	 * We need a counter for the system call parameter order. It starts at 1, and may go all the way
	 * up to 7. We will be stamping this on our parameter variables as we go through
	 */
	system_call->parameters.function_call_parameters = dynamic_array_alloc();
	u_int32_t system_call_parameter_order = 1;

	/**
	 * Spin through the results and emit assignments for every result
	 */
	for(int32_t i = 0; i < parameter_results->current_index; i++){
		/**
		 * Each result assignee will always be of type u64
		 */
		parameter_result_t* result = get_result_at_index(parameter_results, i);
		three_addr_var_t* parameter_assignee = emit_temp_var(u64);

		switch(result->result_type){
			/**
			 * For a constant result, we'll just emit a regular assignment into the parameter
			 * assignee and insert it above the system call
			 */
			case PARAM_RESULT_TYPE_CONST: {
				instruction_t* const_assignment = emit_assignment_with_const_instruction(parameter_assignee, result->param_result.constant_result, line_number);
				insert_instruction_before_given(const_assignment, system_call);
				break;
			}

			/**
			 * For a variable result, we'll just emit a regular assignment into the parameter
			 * assignee and insert it above the system call
			 */
			case PARAM_RESULT_TYPE_VAR: {
				instruction_t* assignment = emit_assignment_instruction(parameter_assignee, result->param_result.variable_result, line_number);
				insert_instruction_before_given(assignment, system_call);
				break;
			}

			/**
			 * Don't know how this could happen, but if it does panic
			 */
			case PARAM_RESULT_TYPE_INITIALIZER:{
				trigger_ice_panic("Initializer result type found in system call");
		   	}
		}

		/**
		 * Whether it was a variable or constant, we'll now stamp the assignee with the parameter number,
		 * bump up the parameter number, and add it to the parameter array
		 */
		parameter_assignee->class_relative_parameter_order = system_call_parameter_order;
		system_call_parameter_order++;
		dynamic_array_add(&(system_call->parameters.function_call_parameters), parameter_assignee);
	}

	/**
	 * Flag that this system call has been lowered. Once that flag is set, we will never
	 * look at the parameter results array again, so we can scrap it
	 */
	system_call->call_storage.has_been_lowered = TRUE;
	parameter_results_array_dealloc(parameter_results);
}


/**
 * Run through every single block in this function and lower any/all function calls 
 * and system calls that we encounter
 *
 * We should flag the lowered function/system calls with their lowered flag set to TRUE. This
 * is important for the printer to properly display everything
 */
static inline void perform_call_lowering_in_function(dynamic_array_t* function_blocks){
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block_to_process = dynamic_array_get_at(function_blocks, i);

		/**
		 * Run through every single instruction and process all of them. Instruction
		 * order should not be modified by lowering so we can do this
		 */
		instruction_t* instruction_cursor = block_to_process->leader_statement;
		while(instruction_cursor != NULL){
			/**
			 * Function calls and system calls are similar at a surface level only. As
			 * such, we split the processing by type to allow for the nuances of each
			 * to be fully captured without having to have a messy function that handles
			 * both
			 */
			switch(instruction_cursor->statement_type){
				case THREE_ADDR_CODE_FUNC_CALL:
				case THREE_ADDR_CODE_INDIRECT_FUNC_CALL: {
					lower_function_call_statement(instruction_cursor);
					break;
				}

				case THREE_ADDR_CODE_SYSTEM_CALL_STMT: {
					lower_system_call_statement(instruction_cursor);
					break;
				}

				default: {
					break;
				}
			}

			instruction_cursor = instruction_cursor->next_statement;
		}
	}
}


/**
 * Populate the initial use counts for our given function blocks by running through
 * every single instruction and updating based on the operands
 */
static inline void populate_use_counts_for_function(dynamic_array_t* function_blocks){
	/**
	 * Before going on we need to reset all of our use counts
	 */
	reset_all_use_counts(&use_count_tracker);

	/**
	 * Now we can spin through the function and populate them
	 */
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);
		
		instruction_t* instruction_cursor = block->leader_statement;
		while(instruction_cursor != NULL){
			/**
			 * The nature of what relies on these counts would be polluted by
			 * the phi-function counts, so we will not count them, at least
			 * for the time being
			 */
			if(instruction_cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
				instruction_cursor = instruction_cursor->next_statement;
				continue;
			}

			increment_use_count_for_variable(instruction_cursor->operands.oir.operand1);
			increment_use_count_for_variable(instruction_cursor->operands.oir.operand2);
			increment_use_count_for_variable(instruction_cursor->operands.oir.source_address_expression.address_operand1);
			increment_use_count_for_variable(instruction_cursor->operands.oir.source_address_expression.address_operand2);
			increment_use_count_for_variable(instruction_cursor->operands.oir.destination_address_expression.address_operand1);
			increment_use_count_for_variable(instruction_cursor->operands.oir.destination_address_expression.address_operand2);
			increment_use_count_for_variable(instruction_cursor->relies_on);

			//If we have an initializer we'll increment it's use count as well
			increment_use_counts_for_intializer_members(instruction_cursor->operands.oir.initializer_operand);

			//If we have function parameters be sure to include those as well
			for(int32_t j = 0; j < instruction_cursor->parameters.function_call_parameters.current_index; j++){
				increment_use_count_for_variable(dynamic_array_get_at(&(instruction_cursor->parameters.function_call_parameters), j));
			}

			instruction_cursor = instruction_cursor->next_statement;
		}
	}
}


/**
 * Remediate a memory address that is *not* in a memory access(load or store) context. This will primarily
 * be hit when we're taking memory addresses or doing pointer arithmetic with arrays
 */
static void remediate_memory_address_variable_in_non_access_context(instruction_window_t* window, instruction_t* instruction){
	/**
	 * If we've survived to down here, we know that we don't have to deal with a global or static
	 * variable. Because of that we can make a few more assumptions that allow us to
	 * handle things in a different way with more potential to optimize several instructions together
	 */
	three_addr_var_t* memory_address_operand;
	if(instruction->statement_type != THREE_ADDR_CODE_LEA_STMT){
		memory_address_operand = instruction->operands.oir.operand1;
	} else {
		memory_address_operand = instruction->operands.oir.source_address_expression.address_operand1;
	}

	symtab_variable_record_t* associated_variable = memory_address_operand->linked_var;

	/**
	 * Special handling if this is a global variable. Global variables will generate 2 instructions on most occassions
	 * the lea instruction to grab the address and then the actual address manipulation in the binary operation. Note that for these steps,
	 * window reconstruction is required
	 *
	 * NOTE: since this is a global variable, it is impossible for a function parameter that is passed via the stack to get caught up in this
	 */
	if(associated_variable != NULL){
		switch(associated_variable->membership){
			case GLOBAL_VARIABLE:
			case STATIC_VARIABLE: {
				switch(instruction->statement_type){
					/**
					 * A global variable address assignment like this will turn into a leaq statement
					 */
					case THREE_ADDR_CODE_ASSN_STMT: {
						//Let the helper emit the statement
						instruction_t* address_instruction = emit_global_variable_address_calculation_oir(instruction->operands.oir.assignee, instruction->operands.oir.operand1, instruction_pointer_variable, instruction->line_number);

						//Insert this after the given instruction
						insert_instruction_after_given(address_instruction, instruction);

						//Once we've done that, the old instruction is useless to us
						delete_statement(instruction);

						//Rebuild the window based around the new instruction
						reconstruct_window(window, address_instruction);

						break;
					}

					/**
					 * A global var address assignment like this will generate
					 * 2 separate instructions. One instruction will hold the global variable address,
					 * while the other holds the actual binary operation
					 */
					case THREE_ADDR_CODE_BIN_OP_STMT: {
						//Let the helper emit the statement. We will use a temp destination for this
						instruction_t* address_instruction = emit_global_variable_address_calculation_oir(emit_temp_var(u64), instruction->operands.oir.operand1, instruction_pointer_variable, instruction->line_number);

						//This goes in before the given one
						insert_instruction_before_given(address_instruction, instruction);

						//We'll now replace op1 with what our assignee here is
						instruction->operands.oir.operand1 = address_instruction->operands.oir.assignee;

						//And now we'll reconstruct around our instruction just ot keep the window in order
						reconstruct_window(window, instruction);

						break;
					}

					/**
					 * A global var address like this will generate one special instruction that is RIP relative
					 * with a constant offset
					 */
					case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT: {
						//Let the helper do all of the work
						instruction_t* address_instruction = emit_global_variable_address_calculation_with_offset_oir(instruction->operands.oir.assignee,
																					 					instruction->operands.oir.operand1,
																					 					instruction_pointer_variable,
																					 					instruction->operands.oir.constant_operand,
																					 					instruction->line_number);

						//Put this in for op1
						instruction->operands.oir.operand1 = address_instruction->operands.oir.assignee;

						//This goes in before the given one
						insert_instruction_before_given(address_instruction, instruction);

						//Now we can delete the old one
						delete_statement(instruction);
						
						//And reconstruct the window around the new one
						reconstruct_window(window, address_instruction);

						break;
					}

					/**
					 * For our store operations, to rememdiate we just need to do everything that we would normally do 
					 * before the store operation and replace the op1 with what we had
					 */
					case THREE_ADDR_CODE_STORE_STATEMENT: {
						//Let the helper emit the statement
						instruction_t* address_instruction = emit_global_variable_address_calculation_oir(emit_temp_var(u64), instruction->operands.oir.operand1, instruction_pointer_variable, instruction->line_number);

						//Put this right before the store
						insert_instruction_before_given(address_instruction, instruction);

						//The assignee here now is our op1 variable
						instruction->operands.oir.operand1 = address_instruction->operands.oir.assignee;

						break;
					}

					/**
					 * For lea operations, to rememdiate we just need to do everything that we would normally do 
					 * before the lea and insert that
					 */
					case THREE_ADDR_CODE_LEA_STMT: {
						//Let the helper emit the statement
						instruction_t* address_instruction = emit_global_variable_address_calculation_oir(emit_temp_var(u64), memory_address_operand, instruction_pointer_variable, instruction->line_number);

						//Put this right before the store
						insert_instruction_before_given(address_instruction, instruction);

						//The assignee here now is our first address operand variable
						instruction->operands.oir.source_address_expression.address_operand1 = address_instruction->operands.oir.assignee;
						
						break;
					}

					//This should never happen
					default: {
						trigger_ice_panic("Unreachable path hit in global/static variable memory address remediation\n");
					}
				}

				/**
				 * We are completely done once we get here so we leave
				 */
				return;
			}

			/**
			 * If the variable is not the type that we're after, we come down to the next section to handle
			 * it in a non-global variable context
			 */
			default:
				break;
		}
	}

	/**
	 * There are two things that we need to account for here: regular memory address vars that
	 * are stack local and variables that are stack passed parameters. The two take different
	 * approaches which is why they are separated over here
	 */
	switch(memory_address_operand->variable_type){
		/**
		 * Regular memory address so we don't need to account for the stack passing aspect. We still
		 * do need to take into consideration that we may have stack passed parameters here that mess
		 * with the base address, so we instead use the "additional offset" field to account for this
		 */
		case VARIABLE_TYPE_MEMORY_ADDRESS: {
			//The additional offset may come from stack passed parameters, and we need to account for it
			int64_t additional_offset = memory_address_operand->memory_address_base_adjustment;

			/**
			 * Extract the stack offset for our use. This will determine how 
			 * we process things down below
			 */
			int64_t stack_offset = memory_address_operand->associated_memory_region.stack_region->function_local_base_address + additional_offset;

			//Go based on what kind of statement that we've got here
			switch(instruction->statement_type){
				/**
				 * If we have an assignment statement, we
				 * can turn this into a lea with an offset or a
				 * straight assignment depending on the offset
				 */
				case THREE_ADDR_CODE_ASSN_STMT: {
					//Make into a lea statement we OFFSET_ONLY operands
					if(stack_offset != 0){
						instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
						three_addr_const_t* stack_offset_const = emit_direct_integer_or_char_constant(stack_offset, u64);
						instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, NULL, stack_offset_const, 0, NULL, ADDRESSING_MODE_OFFSET_ONLY};

					/**
					 * Otherwise, we'll just swap the var out with the stack pointer since
					 * they're one in the same
					 */
					} else {
						instruction->operands.oir.operand1 = stack_pointer_variable;
					}

					break;
				}

				/**
				 * Store statements act very similarly to assignment statements. We
				 * just put the store right after the memory address assignment
				 */
				case THREE_ADDR_CODE_STORE_STATEMENT: {
					//Make it a lea
					if(stack_offset != 0){
						//Emit the stack offset constant
						three_addr_const_t* offset_constant = emit_direct_integer_or_char_constant(stack_offset, u64);

						//Now the lea for our calculation
						instruction_t* lea_statement = emit_lea_offset_only(emit_temp_var(u64), stack_pointer_variable, offset_constant, instruction->line_number);

						//This lea goes in right before the store
						insert_instruction_before_given(lea_statement, instruction);

						//The first operand here is now what the lea calculated
						instruction->operands.oir.operand1 = lea_statement->operands.oir.assignee;

					/**
					 * Otherwise, we'll just swap the var out with the stack pointer since
					 * they're one in the same. We don't need any extra instructions
					 * before the store for this
					 */
					} else {
						instruction->operands.oir.operand1 = stack_pointer_variable;
					}

					break;
				}
					
				/**
				 * For a statement like this, we will merge the existing
				 * constant in. We know that the only two possible operands
				 * with a memory address are Plus/minus, so we only need to 
				 * account for 2 cases here
				 */
				case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT: {
					/**
					 * We have a stack offset to contend with so we'll need to either combine that
					 * offset with our given offset or do 2 separate operations
					 */
					if(stack_offset != 0){
						//Emit the constant
						three_addr_const_t* stack_offset_constant = emit_direct_integer_or_char_constant(stack_offset, i64);

						//Simplify based on what we have
						switch(instruction->op){
							case PLUS: {
								add_constants(stack_offset_constant, instruction->operands.oir.constant_operand);

								//Convert this to a lea
								instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
								instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																												NULL,
																												stack_offset_constant,
																												0,
																												NULL,
																												ADDRESSING_MODE_OFFSET_ONLY};

								//Wipe out what made this a bin op expression
								instruction->op = BLANK;
								instruction->operands.oir.operand1 = NULL;
								instruction->operands.oir.constant_operand = NULL;
								break;
							}

							case MINUS: {
								subtract_constants(stack_offset_constant, instruction->operands.oir.constant_operand);

								//Convert this to a LEA
								instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
								instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																												NULL,
																												stack_offset_constant,
																												0,
																												NULL,
																												ADDRESSING_MODE_OFFSET_ONLY};

								//Wipe out what made this a bin op expression
								instruction->op = BLANK;
								instruction->operands.oir.operand1 = NULL;
								instruction->operands.oir.constant_operand = NULL;
								break;
							}

							/**
							 * If our operand is not a plus or a minus, we will handle this
							 * by emitting a bin op with const to handle the address remedations
							 */
							default: {
								//Holder for our address
								three_addr_var_t* address_result = emit_temp_var(u64);

								//Emit the address calculation
								instruction_t* address_calc = emit_lea_offset_only(address_result, stack_pointer_variable, stack_offset_constant, instruction->line_number);
								insert_instruction_before_given(address_calc, instruction);

								//Now our instruction's op1 becomes this value
								instruction->operands.oir.operand1 = address_result;
								break;
							}
						}

					/**
					 * There's nothing for us to do with the memory address but swap it out
					 * with the stack pointer. However, we will want to convert this into 
					 * a lea if possilbe
					 */
					} else {

						/**
						 * If we have a PLUS, we can make this into a lea
						 */
						if(instruction->op == PLUS){
							//Convert this to a LEA
							instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
							instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																											NULL,
																											instruction->operands.oir.constant_operand,
																											0,
																											NULL,
																											ADDRESSING_MODE_OFFSET_ONLY};

							//Wipe out what made this a BIN_OP
							instruction->operands.oir.constant_operand = NULL;
							instruction->operands.oir.operand1 = NULL;
							instruction->op = BLANK;

						/**
						 * Otherwise it's not LEA eligible so we'll have to leave it as a binary
						 * operation
						 */
						} else {
							instruction->operands.oir.operand1 = stack_pointer_variable;
						}
					}

					break;
				}

				/**
				 * Final and trickiest case. We need to have a memory calculation *and* a regular
				 * calculation stuffed into here, but we only have 2 operands to work with. We will
				 * need to use our special version of a lea for this in most cases
				 */
				case THREE_ADDR_CODE_BIN_OP_STMT: {
					if(stack_offset != 0){
						//Create the offset constant
						three_addr_const_t* stack_offset_constant = emit_direct_integer_or_char_constant(stack_offset, i64);

						/**
						 * If we have a PLUS, then we can turn this into a lea with
						 * registers and an offset
						 */
						if(instruction->op == PLUS){
							//Convert this to a LEA
							instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
							instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																											instruction->operands.oir.operand2,
																											stack_offset_constant,
																											0,
																											NULL,
																											ADDRESSING_MODE_REGISTERS_AND_OFFSET};

							//Wipe out the old fields
							instruction->op = BLANK;
							instruction->operands.oir.operand1 = NULL;
							instruction->operands.oir.operand2 = NULL;

						/**
						 * Any operator besides plus is not compatible with a lea, so we'll need to emit the 
						 * address calculation above and get it tied in that way
						 */
						} else {
							//New variable that will replace op1
							three_addr_var_t* address_result = emit_temp_var(u64);

							//Emit the calculation for our address
							instruction_t* address_calc = emit_lea_offset_only(address_result, stack_pointer_variable, stack_offset_constant, instruction->line_number);
							insert_instruction_before_given(address_calc, instruction);

							//This is now our first operand
							instruction->operands.oir.operand1 = address_result;
						}
						
					/**
					 * If we have no offset we can still try to take this opportunity
					 * to turn our binary operation into a lea if it's compatible
					 */
					} else {
						if(instruction->op == PLUS){
							//Convert this to a LEA
							instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
							instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																											instruction->operands.oir.operand2,
																											NULL,
																											0,
																											NULL,
																											ADDRESSING_MODE_REGISTERS_ONLY};

							//Wipe out all of the old fields
							instruction->op = BLANK;
							instruction->operands.oir.operand1 = NULL;
							instruction->operands.oir.operand2 = NULL;

						} else {
							instruction->operands.oir.operand1 = stack_pointer_variable;
						}
					}

					break;
				}

				/**
				 * If we have a lea statement, we'll just emit an address calculation beforehand
				 * and throw it above the current one. The future lea simplifier
				 * should be able to pick up on the simplification and compress if appropriate
				 */
				case THREE_ADDR_CODE_LEA_STMT: {
					if(stack_offset != 0){
						//Emit the lea
						instruction_t* above_lea = emit_lea_offset_only(emit_temp_var(i64), stack_pointer_variable, emit_direct_integer_or_char_constant(stack_offset, i64), instruction->line_number);

						//Insert it before the current instruction
						insert_instruction_before_given(above_lea, instruction);

						//Replace the address operand
						instruction->operands.oir.source_address_expression.address_operand1 = above_lea->operands.oir.assignee;

					} else {
						instruction->operands.oir.source_address_expression.address_operand1 = stack_pointer_variable;
					}

					break;
				}

				//This should never happen
				default: {
					trigger_ice_panic("Unreachable path hit in  memory address remediation\n");
				}
			}

			//Final break for the case
			break;
		}

		/**
		 * Stack parameter offsets use specialized variables to represent their difference from memory address variables. We
		 * need handling entirely separate from the regular memory addresses to support this
		 */
		case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS: {
			//Grab the additional offset for processing
			int64_t additional_offset = memory_address_operand->memory_address_base_adjustment;

			//Go based on what kind of statement that we've got here
			switch(instruction->statement_type){
				/**
				 * Example:
				 *   t4 <- PARAMATER_MEM<dd_0>
				 *
				 *   Turns into:
				 * 	 t5 <- lea <Stack passed offset region 2>(%rsp)
				 *
				 */
				case THREE_ADDR_CODE_ASSN_STMT: {
					/**
					 * Emit a fresh stack passed parameter offset for this region. Attach the additional offset 
					 * so that, if we're using a memory address after say a function call stack allocation, we
					 * can adjust it accordingly
					 */
					three_addr_const_t* new_address_offset = emit_stack_passed_parameter_offset_constant(memory_address_operand->associated_memory_region.stack_region, u64);
					new_address_offset->constant_adjustment = additional_offset;

					//Turn it into a LEA
					instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
					instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																									NULL,
																									new_address_offset,
																									0,
																									NULL,
																									ADDRESSING_MODE_OFFSET_ONLY};
					break;
				}

				/**
				 * Store statements act very similarly to the assignment
				 * statement, except for our need to put the assignment before the
				 * actual statement. We do not need to account for cases where
				 * the offset from %rsp is 0 because that will never happen
				 */
				case THREE_ADDR_CODE_STORE_STATEMENT: {
					/**
					 * Emit a fresh stack passed parameter offset for this region. Attach the additional offset 
					 * so that, if we're using a memory address after say a function call stack allocation, we
					 * can adjust it accordingly
					 */
					three_addr_const_t* stack_offset_constant = emit_stack_passed_parameter_offset_constant(memory_address_operand->associated_memory_region.stack_region, u64);
					stack_offset_constant->constant_adjustment = additional_offset;

					//Now emit the address calculation
					instruction_t* address_instruction = emit_lea_offset_only(emit_temp_var(u64), stack_pointer_variable, stack_offset_constant, instruction->line_number);

					//This goes in right before the store does
					insert_instruction_before_given(address_instruction, instruction);

					//The first operand now comes from this instruction
					instruction->operands.oir.operand1 = address_instruction->operands.oir.assignee;

					break;
				}

				/**
				 * To remediate a stack parameter address in with a binary operation we may be able to turn
				 * it into a LEA based on the operand. For a plus or minus
				 * Example:
				 *   t4 <- PARAMATER_MEM<dd_0> + 32
				 *
				 *   Turns into:
				 *   t4 <- LEA 32 + <stack passed offset region 2>(rsp)
				 *
				 *  In all other cases besides +/- we will emit a lea above the
				 *  expression and then use that result in place of the old operand1
				 */
				case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT: {
					/**
					 * Emit a fresh stack passed parameter offset for this region. Attach the additional offset 
					 * so that, if we're using a memory address after say a function call stack allocation, we
					 * can adjust it accordingly
					 */
					three_addr_const_t* stack_offset_constant = emit_stack_passed_parameter_offset_constant(memory_address_operand->associated_memory_region.stack_region, u64);
					stack_offset_constant->constant_adjustment = additional_offset;

					/**
					 * If we have a PLUS/MINUS binary operation, we can convert this into a lea statement. Otherwise,
					 * we will keep it as a binary operation expression
					 */
					switch(instruction->op){
						case PLUS: {
							//Simplify our two constants
							add_constants(stack_offset_constant, instruction->operands.oir.constant_operand);

							//Convert this into a lea
							instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
							instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																											NULL,
																											stack_offset_constant,
																											0,
																											NULL,
																											ADDRESSING_MODE_OFFSET_ONLY};
							//Wipe out the old fields
							instruction->op = BLANK;
							instruction->operands.oir.operand1 = NULL;
							instruction->operands.oir.constant_operand = NULL;
							break;
						}

						case MINUS: {
							//Simplify our two constants
							subtract_constants(stack_offset_constant, instruction->operands.oir.constant_operand);

							//Convert this into a lea
							instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
							instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																											NULL,
																											stack_offset_constant,
																											0,
																											NULL,
																											ADDRESSING_MODE_OFFSET_ONLY};
							//Wipe out the old fields
							instruction->op = BLANK;
							instruction->operands.oir.operand1 = NULL;
							instruction->operands.oir.constant_operand = NULL;
							break;
						}

						/**
						 * For anything else we will need to do the address calculation 
						 * above the actual binary operation itself, we cannot cleanly
						 * combine them all into one statement at this point
						 */
						default: {
							three_addr_var_t* calculated_address = emit_temp_var(u64);

							//Create and insert the address calculation
							instruction_t* address_calc = emit_lea_offset_only(calculated_address, stack_pointer_variable, stack_offset_constant, instruction->line_number);
							insert_instruction_before_given(address_calc, instruction);

							//Just replace the first operand with our newly calculated address
							instruction->operands.oir.operand1 = calculated_address;
							break;
						}
					}

					break;
				}

				/**
				 * For binary operations with two variables, we can turn it into a LEA statement if we have an addition
				 * operation. For everything else we will need to put the address calculation above the original statement
				 * and sub it in for op1
				 */
				case THREE_ADDR_CODE_BIN_OP_STMT: {
					//Create the offset constant
					three_addr_const_t* stack_offset_constant = emit_stack_passed_parameter_offset_constant(memory_address_operand->associated_memory_region.stack_region, u64);

					//Add the additional offset in as an adjustment
					stack_offset_constant->constant_adjustment = additional_offset;

					/**
					 * If we have a PLUS, then this can be converted into a LEA statement with
					 * registers and an offset
					 */
					if(instruction->op == PLUS){
						//Convert this into a lea
						instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
						instruction->operands.oir.source_address_expression = (addressing_operands_t){stack_pointer_variable, 
																										instruction->operands.oir.operand2,
																										stack_offset_constant,
																										0,
																										NULL,
																										ADDRESSING_MODE_REGISTERS_AND_OFFSET};
						//Wipe out the old fields
						instruction->op = BLANK;
						instruction->operands.oir.operand1 = NULL;
						instruction->operands.oir.constant_operand = NULL;

					/**
					 * Otherwise we'll need to do an address calculation first and then use the result
					 * of that in the existing binary operation
					 */
					} else {
						three_addr_var_t* calculated_address = emit_temp_var(u64);

						//Create the address calculation and insert it before the binary operation
						instruction_t* address_calc = emit_lea_offset_only(calculated_address, stack_pointer_variable, stack_offset_constant, instruction->line_number);
						insert_instruction_before_given(address_calc, instruction);

						//Finally replace the old op1 with this new calculated address
						instruction->operands.oir.operand1 = calculated_address;
					}

					break;
				}

				/**
				 * For a lea we'll just emit a lea to go above it and let the future simplifier run
				 * determine if any compression can be done
				 */
				case THREE_ADDR_CODE_LEA_STMT: {
					//Create the offset constant
					three_addr_const_t* stack_offset_constant = emit_stack_passed_parameter_offset_constant(memory_address_operand->associated_memory_region.stack_region, u64);

					//Add the additional offset in as an adjustment(it's usually 0)
					stack_offset_constant->constant_adjustment = additional_offset;
					
					//Emit the lea and put it right before our current statement
					instruction_t* lea_statement = emit_lea_offset_only(emit_temp_var(i64), stack_pointer_variable, stack_offset_constant, instruction->line_number);
					insert_instruction_before_given(lea_statement, instruction);

					//Update the first address operand
					instruction->operands.oir.source_address_expression.address_operand1 = lea_statement->operands.oir.assignee;
					break;
				}
				
				default:
					trigger_ice_panic("Unreachable path hit in memory address remediation");
				}

			break;
		}

		default: {
			trigger_ice_panic("Ivalid variable membership found in memory address remediator");
		}	
	}
}


/**
 * Emit a setne three address code statement
 */
static inline instruction_t* emit_setne_code(three_addr_var_t* assignee, three_addr_var_t* relies_on){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Save the assignee
	stmt->operands.oir.assignee = assignee;

	//Save what this relies on
	stmt->relies_on = relies_on;

	//We'll determine the actual instruction type using the helper
	stmt->statement_type = THREE_ADDR_CODE_SETNE_STMT;

	//Once that's done, we'll return
	return stmt;
}


/**
 * Optimize a modulus by power of 2 instruction into a shift instruction. This works slightly
 * differently for signed and unsigned operations but the principle is the same. If we are
 * say modding by 8, if there is going to be a remainder it will be in the first 3 bytes. So,
 * we can just extract the first 3 bytes using an AND operation and avoid doing any division
 * entirely. That principal(with some more elaboration) is what this relies on
 *
 * NOTE: We assume that instruction1 is the one we are dealing with here
 */
static inline void optimize_mod_by_power_of_2(instruction_window_t* window){
	/**
	 * Extract the modulo instruction and the assignee's type, as well as the
	 * type size in bits
	 */
	instruction_t* mod_instruction = window->instruction1;
	u_int32_t line_number = mod_instruction->line_number;
	generic_type_t* type = mod_instruction->operands.oir.assignee->type;
	u_int32_t type_size_in_bits = type->type_size * 8;

	/**
	 * For a signed modulus instruction, we need to preserve the sign
	 * of the dividend. Doing a simple bit mask would not allow for this so
	 * we'll need to have some more logic to extract the sign
	 *
	 * -19 % 4 (say they are BYTEs for simplicity) 
	 *  -19 = 11101101
	 *
	 *  1.) Extract the sign bit by shifting over NUM_BITS - 1
	 *  	11101101 >> 7 = 11111111(make sure it's arithmetic shift so we backfill the bits)
	 *  2.) Now convert this into a bias by shifting right logically
	 *  	11111111 >> 6(NUM_BITS - log2(divisor)) = 00000011(backfills with 0)
	 *  3.) Now add this bias to the original dividend
	 *  	11101101 + 00000011 = 11110000(-16)
	 *  4.) Perform the actual and by NUM_BITS - 1
	 *  	11110000 & 0000011 = 00000000
	 *  5.) Finally undo the bias by subtracting it out
	 *  	00000000 - 00000011 = 00000011 = -3 
	 *
	 *  The entire point of the bias is to make it so that the bitwise and that we do
	 *  to perform the modulo does not corrupt our data. Notice how if we have just 
	 *  done the bitwise AND on -19 we would've gotten positive 5 which is not correct
	 *
	 *  Yes this does take one instruction and spawn it into many, but we need to remember
	 *  that the idivX instruction that we would have been using will sometimes take 50+
	 *  cycles to run. This is ultimately much faster
	 */
	if(is_type_signed(type) == TRUE){
		/**
		 * We'll first need the log2 of the divisor. Another way to think of
		 * this is - we'll need the number of bits that we need to represent
		 * the divisor. So for example if we have 8, we need 3 bits, and so
		 * on. We'll use this to compute 2^n - 1 for our bitwise AND mask
		 */
		u_int32_t divisor_log2 = log2_of_constant(mod_instruction->operands.oir.constant_operand);
		u_int32_t and_mask = (1 << divisor_log2) - 1;

		/**
		 * Step 1: Extract the sign bit, backfilling with either 1's or 0's as we go. Since we are
		 * looking to backfill we *must* use an arithmetic right shift here
		 */
		three_addr_var_t* first_shift_result = emit_temp_var(type);
 		three_addr_const_t* num_bits_first_shift = emit_direct_integer_or_char_constant(type_size_in_bits - 1, type);
		instruction_t* arithmetic_shift = emit_binary_operation_with_const_instruction(first_shift_result, mod_instruction->operands.oir.operand1, R_SHIFT, num_bits_first_shift, line_number);

		/**
		 * IMPORTANT - flag that we need to force this to be signed regardless of
		 * anything else
		 */
		arithmetic_shift->optional_storage.forced_signedness = FORCED_SIGNED;
		insert_instruction_before_given(arithmetic_shift, mod_instruction);

		/**
		 * Step 2: Fully convert into our bias by shifting right logically now by our number of bits 
		 * MINUS the log2 of the divisor. This will backfill with zeros so that, if our dividend was
		 * negative, we will have only the first few bits filled in with ones
		 */
		three_addr_var_t* bias_temp_var = emit_temp_var(type);
		three_addr_const_t* bias_shift_constant = emit_direct_integer_or_char_constant(type_size_in_bits - divisor_log2, type);
		instruction_t* logical_shift = emit_binary_operation_with_const_instruction(bias_temp_var, first_shift_result, R_SHIFT, bias_shift_constant, line_number);

		/**
		 * IMPORTANT - flag that we need to force this to be unsigned so that it is a logical shift
		 * regardless of anything else
		 */
		logical_shift->optional_storage.forced_signedness = FORCED_UNSIGNED;
		insert_instruction_after_given(logical_shift, arithmetic_shift);

		/**
		 * Step 3: Add this bias to the original dividend. This gets us a value that 
		 * is "safe" to perform our bitwise and on to do the actual modulo
		 */
		three_addr_var_t* lea_result = emit_temp_var(type);
		instruction_t* lea_addition = emit_lea_operands_only(lea_result, mod_instruction->operands.oir.operand1, bias_temp_var, line_number);
		insert_instruction_after_given(lea_addition, logical_shift);

		/**
		 * Step 4: Now we can perform the actual bitwise AND that extracts the
		 * lowest log2(divisor) bits from our new adjusted value
		 */
		three_addr_var_t* bitwise_and_result = emit_temp_var(type);
		three_addr_const_t* bitwise_and_constant = emit_direct_integer_or_char_constant(and_mask, type);
		instruction_t* and_instruction = emit_binary_operation_with_const_instruction(bitwise_and_result, lea_result, SINGLE_AND, bitwise_and_constant, line_number);
		insert_instruction_after_given(and_instruction, lea_addition);

		/**
		 * Step 5: Finally we can now undo the bias that we added in to make this safe by subtracting
		 * it out. This will actually conclude all of the operations that we need to do for the official
		 * optimization
		 */
		three_addr_var_t* final_addition_result = emit_temp_var(type);
		instruction_t* undo_mask = emit_binary_operation_instruction(final_addition_result, bitwise_and_result, MINUS, bias_temp_var, line_number);
		insert_instruction_after_given(undo_mask, and_instruction);

		/**
		 * Final cleanup: move the safe dividend result into the actual assignee temp var from
		 * the original instruction to maintain consistency
		 */
		instruction_t* result_movement = emit_assignment_instruction(mod_instruction->operands.oir.assignee, final_addition_result, mod_instruction->line_number);
		insert_instruction_after_given(result_movement, undo_mask);

		/**
		 * The original modulo is now bunk - delete it and then rebuild
		 * around the final result movement
		 */
		delete_statement(mod_instruction);
		reconstruct_window(window, result_movement);

	/**
	 * For an unsigned modulus operation, we don't need to worry about the sign
	 * at all so we can simply use the and trick:
	 *
	 *  x % 2^n = x & (2^n - 1) -> Extract the bits in the nth position
	 *
	 *  For example:
	 *
	 *  5 % 2 -> 5 & 2^1 - 1 = 5 & 1
	 *
	 *  5 = 0101
	 *  1 = 0001
	 *
	 *  5 & 1 = 1
	 * 	So the result is just 1
	 */
	} else {
		/**
		 * We'll first need the log2 of the divisor. Another way to think of
		 * this is - we'll need the number of bits that we need to represent
		 * the divisor. So for example if we have 8, we need 3 bits, and so
		 * on. We'll use this to compute 2^n - 1 for our bitwise AND mask
		 */
		u_int32_t divisor_log2 = log2_of_constant(mod_instruction->operands.oir.constant_operand);
		u_int32_t and_mask = (1 << divisor_log2) - 1;
		three_addr_const_t* and_mask_constant = emit_direct_integer_or_char_constant(and_mask, type);

		/**
		 * Once we have the constant, all that we need to do to make this work is update
		 * the operand to be a &, and replace the constant. Beyond that we should be set
		 */
		mod_instruction->op = SINGLE_AND;
		mod_instruction->operands.oir.constant_operand = and_mask_constant;
	}
}


/**
 * Fetch the initial padding for an elaborative parameter type. Remember that elaborative
 * parameter types always have a 4 byte counter as the first element, followed by any needed 
 * padding, which is then followed by anything else that needs to be added on
 *
 * Sample:
 * 	count -> 4 bytes
 * 	padding -> 12 bytes
 * 	16 byte aligned struct -> 16 bytes
 *
 * 	So if we were doing "param[0]", we'd actually need to start by adding 16 bytes on to account 
 *  for the counter and the padding
 */
static inline int64_t get_initial_padding_for_elaborative_type(generic_type_t* elaborative_type){
	//We always start off with 4 bytes of padding
	int64_t padding_before_first_element = 4;

	//Get what we need to align by using our special rules
	int64_t alignment_size = get_alignment_size_for_elaborative_param(elaborative_type);

	/**
	 * If we don't have any additional padding needed, then that is fine. Otherwise, we will get
	 * the padding that is needed and add it on here. Realistically that would mean that it has
	 * to be 8 or 16 byte aligned, so we can actually just reassign what the first element padding is here
	 */
	if(padding_before_first_element % alignment_size != 0){
		padding_before_first_element = alignment_size;
	}

	//Give back what we have before the first element
	return padding_before_first_element;
}


/**
 * Convert a three_addr_code_elaborative_param_offset expression into a constant assignment for later optimizations. This
 * only exists in the IR for clarity and prior work
 */
static void convert_elaborative_param_offset_to_constant_assignment(instruction_t* elaborative_param_offset){
	//Get the starting alignment that we need to add
	three_addr_var_t* base_address_variable = elaborative_param_offset->operands.oir.operand1;
	int64_t padding_before_first_element = get_initial_padding_for_elaborative_type(base_address_variable->type);

	//Emit the offset constant for our padding before the first element
	three_addr_const_t* offset_constant = emit_direct_integer_or_char_constant(padding_before_first_element, u64);
	
	/**
	 * Now convert this into a constant assignment. Be sure to also wipe out operand1
	 * as it's not longer needed
	 */
	elaborative_param_offset->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;
	elaborative_param_offset->operands.oir.constant_operand = offset_constant;
	elaborative_param_offset->operands.oir.operand1 = NULL;
}


/**
 * Combine an assignment operation with the first address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the assignment, and the second
 * is the addressing operation
 *
 * The operand side tells us whether we should be using the source or destination memory
 * address operands for this
 */
static inline void combine_assignment_with_address_operand1(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	instruction_t* assignment = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	//Copy this over to do the combination
	operands_to_combine->address_operand1 = assignment->operands.oir.operand1;

	//Scrap the first statement
	delete_statement(assignment);

	//Rebuild around the addressing operation
	reconstruct_window(window, addressing_operation);
	*changed = TRUE;
}


/**
 * Combine a constant assignment operation with the first address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the constant assignment, and the second
 * is the addressing operation
 *
 * The operand side tells us whether we should be using the source or destination memory
 * address operands for this
 */
static inline void combine_constant_assignment_with_address_operand1(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract these for convenience
	instruction_t* constant_assignment = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	switch(operands_to_combine->addressing_mode){
		/**
		 * LEA ONLY
		 *
		 * t4 <- 4
		 * leaq 4(t4), t5
		 *
		 * Can become
		 * t5 <- 8
		 */
		case ADDRESSING_MODE_OFFSET_ONLY: {
			//Skip if it is not a lea
			if(addressing_operation->statement_type != THREE_ADDR_CODE_LEA_STMT){
				break;
			}

			//Add the two constants together
			add_constants(operands_to_combine->address_offset, constant_assignment->operands.oir.constant_operand);

			//Move the address offset over, NULL out the old address operand
			addressing_operation->operands.oir.constant_operand = operands_to_combine->address_offset;
			addressing_operation->operands.oir.operand1 = operands_to_combine->address_operand1;

			//Completely NULL out all of these operands now
			*operands_to_combine = (addressing_operands_t){NULL, NULL, NULL, 0, NULL, ADDRESSING_MODE_NONE};

			//This is now an assign const statement
			addressing_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

			//Delete the first operation
			delete_statement(constant_assignment);

			//Rebuild around the second
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Scenario
		 * t4 <- 4
		 * leaq (t4, t5), t6
		 *
		 * Can become
		 * leaq 4(t5), t6
		 */
		case ADDRESSING_MODE_REGISTERS_ONLY: {
			//Copy the constant over
			operands_to_combine->address_offset = constant_assignment->operands.oir.constant_operand;

			//Move the address operand over, NULL out the second one
			operands_to_combine->address_operand1 = operands_to_combine->address_operand2;
			operands_to_combine->address_operand2 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

			//Delete the first statement
			delete_statement(constant_assignment);

			//Rebuild around the second
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Scenario
		 * t4 <- 4
		 * leaq 500(t4, t5), t6
		 *
		 * Can become
		 * leaq 504(t5), t6
		 */
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
			//First add the constant with our existing offset
			add_constants(operands_to_combine->address_offset, constant_assignment->operands.oir.constant_operand);

			//Move the address operand over, NULL out the second one
			operands_to_combine->address_operand1 = operands_to_combine->address_operand2;
			operands_to_combine->address_operand2 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

			//Remove the first statement
			delete_statement(constant_assignment);

			//Rebuild around the second
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Scenario
		 * t4 <- 4
		 * leaq (t4, t5, 8), t6
		 *
		 * Can become
		 * leaq 4(, t5, 8), t6
		 */
		case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
			//Move the constant over
			operands_to_combine->address_offset = constant_assignment->operands.oir.constant_operand;

			//NULL out the first address operand and update the addressing mode
			operands_to_combine->address_operand1 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE;

			//Delete the first statement
			delete_statement(constant_assignment);

			//Rebuild around the second
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Scenario
		 * t4 <- 4
		 * leaq 500(t4, t5, 8), t6
		 *
		 * Can become
		 * leaq 504(, t5, 8), t6
		 */
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
			//Add the first constant with the existing offset constant
			add_constants(operands_to_combine->address_offset, constant_assignment->operands.oir.constant_operand);

			//NULL out the first address operand and flip the addressing mode
			operands_to_combine->address_operand1 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE;

			//Now delete the first statement
			delete_statement(constant_assignment);

			//Rebuild around the second
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Generic unsupported case - we ignore this and keep going
		 */
		default: {
			break;
		}
	}
}


/**
 * Combine a binary operation with the first address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the binary operation, and the second
 * is the addressing operation
 *
 * The operand side tells us whether we should be using the source or destination memory
 * address operands for this
 */
static inline void combine_binary_operation_with_address_operand1(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract for convenience
	instruction_t* binary_operation = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	/**
	 * We are only able to do this *if* we have an addition binary operation.
	 * Anything else is not going to work *if* we're doing an address_operand1
	 * compression
	 */
	if(binary_operation->op != PLUS){
		return;
	}

	switch(operands_to_combine->addressing_mode){
		/**
		 * Combine:
		 * 	t5 <- t6 + t7
		 * 	store (t5) <- 8
		 *
		 * Into
		 * store (t6, t7) <- 8
		 */
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY: {
			//Copy the two operands over and flip this to REGISTERS_ONLY
			operands_to_combine->address_operand1 = binary_operation->operands.oir.operand1;
			operands_to_combine->address_operand2 = binary_operation->operands.oir.operand2;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_ONLY;

			//Scrap the old binary operation
			delete_statement(binary_operation);

			//Rebuilt around addressing operation
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Combine:
		 * 	t5 <- t6 + t7
		 * 	store 4(t5) <- 8
		 *
		 * Into
		 * store 4(t6, t7) <- 8
		 */
		case ADDRESSING_MODE_OFFSET_ONLY: {
			//Copy the two operands over and flip this to REGISTERS_AND_OFFSET
			operands_to_combine->address_operand1 = binary_operation->operands.oir.operand1;
			operands_to_combine->address_operand2 = binary_operation->operands.oir.operand2;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;

			//Scrap the old binary operation
			delete_statement(binary_operation);

			//Rebuilt around addressing operation
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		//Unsupported - do nothing
		default: {
			break;
		}
	}
}


/**
 * Combine a constant binary operation with the first address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the constant binary operation, and the second
 * is the addressing operation
 *
 * The operand side tells us whether we should be using the source or destination memory
 * address operands for this
 */
static inline void combine_constant_binary_operation_with_address_operand1(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract for convenience
	instruction_t* constant_binary_operation = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;	

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	/**
	 * We are only able to do this *if* we have an addition/subtraction binary operation.
	 * Anything else is not going to work *if* we're doing an address_operand1
	 * compression
	 */
	switch(constant_binary_operation->op){
		case PLUS: {
			switch(operands_to_combine->addressing_mode){
				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store (t5) <- 8
				 *
				 * Into
				 * store 4(t6) <- 8
				 */
				case ADDRESSING_MODE_BASE_ADDRESS_ONLY: {
					//Copy the operands over and flip the mode to OFFSET_ONLY
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuilt around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store 8(t5) <- 8
				 *
				 * Into
				 * store 12(t6) <- 8
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//Add the new constant to the existing offset
					add_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuilt around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store 8(t5, t7) <- 8
				 *
				 * Into
				 * store 12(t6, t7) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
					//Add the first instruction's constant to the existing offset
					add_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//No mode changes, just delete the old bin op
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store x1(t5) <- 8
				 *
				 * Into
				 * store 4+x1(t6) <- 8
				 */
				case ADDRESSING_MODE_RIP_RELATIVE: {
					//Copy the offset and operand over and flip the mode
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store 8+x1(t5) <- 8
				 *
				 * Into
				 * store 12+x1(t6) <- 8
				 */
				case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET: {
					//Add the first instruction's constant to the existing operand
					add_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store 4(t5, t7, 8) <- 8
				 *
				 * Into
				 * 	store 8(t6, t7, 8) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
					//Add the first instruction's constant to the existing operand
					add_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store (t5, t7) <- 8
				 *
				 * Into
				 * 	store 4(t6, t7) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_ONLY: {
					//Copy over the constant, first address operand and flip the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 + 4 
				 * 	store (t5, t7, 8) <- 8
				 *
				 * Into
				 * 	store 4(t6, t7, 8) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
					//Copy over the constant, first address operand and flip the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation 
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				//Unsupported - just do nothing
				default: {
					break;
				}
			}

			break;
		}

		case MINUS: {
			switch(operands_to_combine->addressing_mode){
				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store (t5) <- 8
				 *
				 * Into
				 * store -4(t6) <- 8
				 */
				case ADDRESSING_MODE_BASE_ADDRESS_ONLY: {
					//Make sure that constant can be signed(i64) and then negate it
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					negate_three_address_consant(constant_binary_operation->operands.oir.constant_operand);

					//Copy the first operand, constant and flip the mode
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuilt around the addressing operation 
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store 8(t5) <- 8
				 *
				 * Into
				 * store 4(t6) <- 8
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//Make sure that we can go negative here if need be by forcing to an i64, then subtract the other constant from it
					coerce_three_address_constant_to_given_type(operands_to_combine->address_offset, i64);
					subtract_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuilt around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store 8(t5, t7) <- 8
				 *
				 * Into
				 * store 4(t6, t7) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
					//Make sure that we can go negative here if need be by forcing to an i64, then subtract the other constant from it
					coerce_three_address_constant_to_given_type(operands_to_combine->address_offset, i64);
					subtract_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//No mode changes, just delete the old bin op
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store x1(t5) <- 8
				 *
				 * Into
				 * store -4+x1(t6) <- 8
				 */
				case ADDRESSING_MODE_RIP_RELATIVE: {
					//Convert this constant to an i64 and negate it
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					negate_three_address_consant(constant_binary_operation->operands.oir.constant_operand);

					//Copy the offset and operand over and flip the mode
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store 8+x1(t5) <- 8
				 *
				 * Into
				 * store 4+x1(t6) <- 8
				 */
				case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET: {
					//Convert the existing offset to an i64 so that we can go negative if need be, then subtract the other constant from it
					coerce_three_address_constant_to_given_type(operands_to_combine->address_offset, i64);
					subtract_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store 8(t5, t7, 8) <- 8
				 *
				 * Into
				 * 	store 4(t6, t7, 8) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
					//Convert this to an i64 so that we can go negative if need be, then subtract the other constant from it
					coerce_three_address_constant_to_given_type(operands_to_combine->address_offset, i64);
					subtract_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the operand over
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store (t5, t7) <- 8
				 *
				 * Into
				 * 	store -4(t6, t7) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_ONLY: {
					//Convert this to an i64 so that we know for sure we can negate and then negate it
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					negate_three_address_consant(constant_binary_operation->operands.oir.constant_operand);

					//Copy over the contsant, first operand and flip the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- t6 - 4 
				 * 	store (t5, t7, 8) <- 8
				 *
				 * Into
				 * 	store -4(t6, t7, 8) <- 8
				 */
				case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
					//Convert this to an i64 so that we know for sure we can negate, then negate it
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					negate_three_address_consant(constant_binary_operation->operands.oir.constant_operand);

					//Copy over the contsant, first operand and flip the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand1 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//Scrap the old binary operation
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation 
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				//Unsupported - just do nothing
				default: {
					break;
				}
			}

			break;
		}

		/**
		 * Something unsupported so we skip it
		 */
		default: {
			break;
		}
	}
}


/**
 * Combine a lea operation with the first address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the lea operation, and the second
 * is the addressing operation
 */
static inline void combine_lea_with_address_operand1(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract for convenience
	instruction_t* lea_statement = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	//Get a pointer to this for ease of access
	addressing_operands_t* lea_operands = &(lea_statement->operands.oir.source_address_expression);

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	switch(operands_to_combine->addressing_mode){
		/**
		 * Combine:
		 * 	t5 <- 4(t4)
		 * 	store (t5, t6) <- 11
		 *
		 * 	Into:
		 *
		 * 	store 4(t4, t6) <- 11
		 *
		 *  This is only valid for LEA's where we've got an offset only addressing mode
		 */
		case ADDRESSING_MODE_REGISTERS_ONLY: {
			//Only valid combo is an offset only addressing mode
			if(lea_operands->addressing_mode != ADDRESSING_MODE_OFFSET_ONLY){
				break;
			}

			//Copy over the address offset and first address operand, and the addressing mode
			operands_to_combine->address_operand1 = lea_operands->address_operand1;
			operands_to_combine->address_offset = lea_operands->address_offset;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;

			//We can now delete the lea and rebuild the window
			delete_statement(lea_statement);

			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}


		/**
		 * Combine:
		 * 	t14 <- 20(stack_pointer_0)
		 * 	store (t14, t8, 4) <- 27
		 *
		 *  Into:
		 *  store 20(t14, t8, 4) <- 27
		 */
		case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
			//Only valid option is the offset only addressing mode
			if(lea_operands->addressing_mode != ADDRESSING_MODE_OFFSET_ONLY){
				break;
			}

			//Copy over the address operand and the offset, and change the mode
			operands_to_combine->address_operand1 = lea_operands->address_operand1;
			operands_to_combine->address_offset = lea_operands->address_offset;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

			//We can now delete the lea and rebuild the window
			delete_statement(lea_statement);

			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Combine:
		 * 	t14 <- 20(stack_pointer_0)
		 * 	store 25(t14, t8, 4) <- 27
		 *
		 *  Into:
		 *  store 45(t14, t8, 4) <- 27
		 */
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
			//Only valid option is the offset only addressing mode
			if(lea_operands->addressing_mode != ADDRESSING_MODE_OFFSET_ONLY){
				break;
			}

			//Add the two constants - result is in the first one
			add_constants(operands_to_combine->address_offset, lea_operands->address_offset);

			//Copy over the first address operand
			operands_to_combine->address_operand1 = lea_operands->address_operand1;

			//We can now delete the lea and rebuild the window
			delete_statement(lea_statement);

			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Combine:
		 * 	t5 <- 4(t4)
		 * 	store 8(t5, t6) <- 11
		 *
		 * 	Into:
		 *
		 * 	store 12(t4, t6) <- 11
		 *
		 *  This is only valid for LEA's where we've got an offset only addressing mode
		 */
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
			//Only valid combo is an offset only addressing mode
			if(lea_operands->addressing_mode != ADDRESSING_MODE_OFFSET_ONLY){
				break;
			}

			//Copy over the first address operand
			operands_to_combine->address_operand1 = lea_operands->address_operand1;

			//Add the two offsets together
			add_constants(operands_to_combine->address_offset, lea_operands->address_offset);

			//We can now delete the lea and rebuild the window
			delete_statement(lea_statement);

			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Combine:
		 * 	t5 <- 4(t4, t6, 2)
		 * 	store (t5) <- 4
		 *
		 * Into 
		 * 	store 4(t4, t6, 2) <- 4
		 *
		 * This is a case where we can just copy the child's mode over
		 * completely along with all of it's data
		 */
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY: {
			//Copy all of the operands over
			*operands_to_combine = *lea_operands;

			//Delete the redundant statement
			delete_statement(lea_statement);

			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Combine:
		 * 	t5 <- 4(t4, t6, 2)
		 * 	store 4(t5) <- 4
		 *
		 * Into 
		 * 	store 8(t4, t6, 2) <- 4
		 *
		 * This is also a case where we can just copy the child's mode over
		 * completely along with all of it's data, however we'll first need
		 * to add the offset constant *if* one of them exists
		 */
		case ADDRESSING_MODE_OFFSET_ONLY: {
			//If we have an offset in the lea then add it to our given one
			if(does_addressing_mode_use_offset_constant(lea_operands->addressing_mode) == TRUE){
				add_constants(operands_to_combine->address_offset, lea_operands->address_offset);

				//Copy the addressing mode over
				operands_to_combine->addressing_mode = lea_operands->addressing_mode;
			
			/**
			 * If we get here, then the combined value does *not* use the addressing mode, but we know that our
			 * original operation does. We will need to update the addressing mode to reflect that we do have
			 * an offset
			 */
			} else {
				switch(lea_operands->addressing_mode){
					case ADDRESSING_MODE_INDEX_AND_SCALE:
						operands_to_combine->addressing_mode = ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE; 
						break;

					case ADDRESSING_MODE_REGISTERS_ONLY:
						operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET; 
						break;

					case ADDRESSING_MODE_RIP_RELATIVE:
						operands_to_combine->addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET; 
						break;

					case ADDRESSING_MODE_REGISTERS_AND_SCALE:
						operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE; 
						break;

					/**
					 * By default just copy the type over
					 */
					default:
						operands_to_combine->addressing_mode = lea_operands->addressing_mode;
						break;
				}

			}

			/**
			 * Copy everything *except* the offset, that should have been handled above to avoid incorrect
			 * NULL values where they should not be
			 */
			operands_to_combine->address_operand1 = lea_operands->address_operand1;
			operands_to_combine->address_operand2 = lea_operands->address_operand2;
			operands_to_combine->rip_offset_var = lea_operands->rip_offset_var;
			operands_to_combine->address_multiplier = lea_operands->address_multiplier;

			//Delete the redundant statement
			delete_statement(lea_statement);

			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}
		
		/**
		 * Anything else is an unsupported combination so just leave
		 */
		default:
			break;
	}
}


/**
 * Combine an assignment operation with the second address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the assignment, and the second
 * is the addressing operation
 */
static inline void combine_assignment_with_address_operand2(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract for convenience
	instruction_t* assignment = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	//Copy it over
	operands_to_combine->address_operand2 = assignment->operands.oir.operand1;

	//Scrap the first statement
	delete_statement(assignment);

	//Rebuilt the window around the addressing operation
	reconstruct_window(window, addressing_operation);
	*changed = TRUE;
}


/**
 * Combine a constant assignment operation with the second address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the constant assignment, and the second
 * is the addressing operation
 */
static inline void combine_constant_assignment_with_address_operand2(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract for convenience
	instruction_t* constant_assignment = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	switch(operands_to_combine->addressing_mode){
		/**
		 * Going from:
		 * 	t4 <- 2
		 * 	store 4(t5, t4) <- x1
		 *
		 * To 
		 *  store 6(t5) <- x1
		 */
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
			//Add the two constants(result in the first operand)
			add_constants(operands_to_combine->address_offset, constant_assignment->operands.oir.constant_operand);

			//NULL out the old second operand, and update the mode to be OFFSET_ONLY
			operands_to_combine->address_operand2 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

			//Delete the first statement
			delete_statement(constant_assignment);

			//Rebuilt around the addressing operation
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Going from:
		 * 	t4 <- 2
		 * 	store 4(t5, t4, 8) <- x1
		 *
		 * To 
		 *  store 20(t5) <- x1
		 */
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
			//Step 1: multiply the assigned constant with the multiplicand
			multiply_constant_by_raw_int64_value(constant_assignment->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);

			//Now add it with the actual offset
			add_constants(operands_to_combine->address_offset, constant_assignment->operands.oir.constant_operand);

			//NULL out the second operand and update the mode
			operands_to_combine->address_operand2 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

			//Delete the constant assignment
			delete_statement(constant_assignment);

			//Rebuilt around the addressing operation
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Going from:
		 * 	t4 <- 2
		 * 	store (t5, t4) <- x1
		 *
		 * To 
		 *  store 2(t5) <- x1
		 */
		case ADDRESSING_MODE_REGISTERS_ONLY: {
			//Copy over the offset, NULL out the second address, and update the mode
			operands_to_combine->address_offset = constant_assignment->operands.oir.constant_operand;
			operands_to_combine->address_operand2 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

			//Delete the constant assignment
			delete_statement(constant_assignment);

			//Rebuilt around the addressing operation
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}

		/**
		 * Going from:
		 * 	t4 <- 2
		 * 	store (t5, t4, 8) <- x1
		 *
		 * To 
		 *  store 16(t5) <- x1
		 */
		case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
			//First multiply the constant
			multiply_constant_by_raw_int64_value(constant_assignment->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);

			//Copy over the offset, NULL out the second operand and change the mode
			operands_to_combine->address_offset = constant_assignment->operands.oir.constant_operand;
			operands_to_combine->address_operand2 = NULL;
			operands_to_combine->addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;

			//Delete the constant assignment
			delete_statement(constant_assignment);

			//Rebuilt around the addressing operation
			reconstruct_window(window, addressing_operation);
			*changed = TRUE;
			break;
		}
		
		//Unsupported case - do nothing
		default:
			break;
	}
}


/**
 * Combine a constant binary operation with the second address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the constant binary operation, and the second
 * is the addressing operation
 */
static inline void combine_constant_binary_operation_with_address_operand2(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract for convenience
	instruction_t* constant_binary_operation = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	/**
	 * Handle cases where the second addressing operand
	 * has a binary operation with a constant offset
	 * to be combined with it. Unlike the first operand,
	 * we need to consider cases where have a *(STAR) or
	 * +(PLUS) operation here
	 *
	 * For the STAR case, we need to remember that only certain powers
	 * of 2 are addressing mode compatible and account for that in our selection
	 */
	switch(constant_binary_operation->op){
		case STAR: {
			/**
			 * For STAR, it has to be a lea compatible power of 2. If it is not then we leave now
			 */
			if(is_constant_lea_compatible_power_of_2(constant_binary_operation->operands.oir.constant_operand) == FALSE){
				break;
			}

			switch(operands_to_combine->addressing_mode){
				/**
				 * Case where we have:
				 * 	t4 <- t3 * 8
				 * 	store 8(t2, t4) <- 5
				 *
				 * 	Can become
				 * 	store 8(t2, t3, 8) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
					//Copy over the multiplier, second operand and update the mode
					operands_to_combine->address_multiplier = constant_binary_operation->operands.oir.constant_operand->constant_value.signed_long_constant;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//We no longer need the first statement
					delete_statement(constant_binary_operation);

					//Rebuilt around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 * 8
				 * 	store (t2, t4) <- 5
				 *
				 * 	Can become
				 * 	store (t2, t3, 8) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_ONLY: {
					//Copy over the multiplier, second operand and update the mode
					operands_to_combine->address_multiplier = constant_binary_operation->operands.oir.constant_operand->constant_value.signed_long_constant;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_SCALE;

					//We no longer need the first statement
					delete_statement(constant_binary_operation);

					//Rebuilt around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Anything else that *already* has an existing scale would not be worth it for this
				 * optimization becuase multipliying out would blow away the existing scale and
				 * make it lea incompatible
				 *
				 * 	t4 <- t3 * 8
				 * 	store (t2, t4, 8) <- 5
				 *
				 * 	Can become
				 * 	store (t2, t3, 64) <- 5
				 * 				   ^
				 * 				   |
				 * 				  BAD
				 *
				 * As such, we don't bother doing this with anything that already has a scale
				 */
				default:
					break;
			}

			break;
		}

		case PLUS: {
			switch(operands_to_combine->addressing_mode){
				/**
				 * Case where we have:
				 * 	t4 <- t3 + 8
				 * 	store (t2, t4) <- 5
				 *
				 * 	Can become
				 * 	store 8(t2, t3) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_ONLY: {
					//Copy over the address offset, second operand and update the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 + 8
				 * 	store 8(t2, t4) <- 5
				 *
				 * 	Can become
				 * 	store 16(t2, t3) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
					//Add the first operation's constant to the existing offset
					add_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the address operand over
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 + 8
				 * 	store 8(t2, t4, 8) <- 5
				 *
				 * 	Conceptually this is the same as:
				 * 		8 + t2 + (t3 + 8) * 8
				 * 		8 + t2 + t3 * 8 + 64
				 * 		72 + t2 + t3 * 8
				 * 		72(t2, t3, 8)
				 *
				 * 	Can become
				 * 	store 72(t2, t3, 8) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
					//Multiply the existing constant by the address multiplier
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);

					//Now sum it into the existing offset
					add_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the address operand over
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 + 8
				 * 	store (t2, t4, 8) <- 5
				 *
				 * 	Conceptually this is the same as:
				 * 		t2 + (t3 + 8) * 8
				 * 		t2 + t3 * 8 + 64
				 * 		64 + t2 + t3 * 8
				 * 		64(t2, t3, 8)
				 *
				 * 	Can become
				 * 	store 64(t2, t3, 8) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
					//Multiply the existing constant by the address multiplier
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);

					//Add the offset, update the second operand and change the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 + 8
				 * 	leaq (, t4, 8), t7 
				 *
				 * 	Conceptually this is the same as:
				 * 		(t3 + 8) * 8
				 * 		t3 * 8 + 64
				 * 		64 + t3 * 8
				 * 		64(, t3, 8)
				 *
				 * 	Can become
				 * 	leaq 64(, t4, 8), t7 
				 */
				case ADDRESSING_MODE_INDEX_AND_SCALE: {
					//Multiply the existing constant by the address multiplier
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);

					//Add the offset, update the second operand and change the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 + 8
				 * 	leaq 72(, t4, 8), t7 
				 *
				 * 	Conceptually this is the same as:
				 * 		72 + (t3 + 8) * 8
				 * 		72 + t3 * 8 + 64
				 * 		136 + t3 * 8
				 * 		136(, t3, 8)
				 *
				 * 	Can become
				 * 	leaq 136(, t4, 8), t7 
				 */
				case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE: {
					//Multiply the existing constant by the address multiplier
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);
					
					//Now add the result to the existing address offset
					add_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the address operand over
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				//Anything else we don't support so leave it as-is
				default:
					break;
			}

			break;
		}

		case MINUS: {
			switch(operands_to_combine->addressing_mode){
				/**
				 * Case where we have:
				 * 	t4 <- t3 - 8
				 * 	store (t2, t4) <- 5
				 *
				 * 	Can become
				 * 	store -8(t2, t3) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_ONLY: {
					//Force this constant to be an i64 and then negate it
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					negate_three_address_consant(constant_binary_operation->operands.oir.constant_operand);

					//Copy the constant and second operand and update the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 - 8
				 * 	store 16(t2, t4) <- 5
				 *
				 * 	Can become
				 * 	store 8(t2, t3) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
					//Convert the existing offset to an i64 so that it can go negative, then subtract the other constant from it
					coerce_three_address_constant_to_given_type(operands_to_combine->address_offset, i64);
					subtract_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the address operand over
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 - 8
				 * 	store 8(t2, t4, 8) <- 5
				 *
				 * 	Conceptually this is the same as:
				 * 		8 + t2 + (t3 - 8) * 8
				 * 		8 + t2 + t3 * 8 - 64
				 * 		-56 + t2 + t3 * 8
				 * 		-56(t2, t3, 8)
				 *
				 * 	Can become
				 * 	store 56(t2, t3, 8) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
					//Convert both of these constants to i64's so that they can go negative
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					coerce_three_address_constant_to_given_type(operands_to_combine->address_offset, i64);

					//Multiply the existing constant by the address multiplier, then subtract it from our given offset
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);
					subtract_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the address operand over
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 - 8
				 * 	store (t2, t4, 8) <- 5
				 *
				 * 	Conceptually this is the same as:
				 * 		t2 + (t3 - 8) * 8
				 * 		t2 + t3 * 8 - 64
				 * 		-64 + t2 + t3 * 8
				 * 		-64(t2, t3, 8)
				 *
				 * 	Can become
				 * 	store 64(t2, t3, 8) <- 5
				 */
				case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
					//Convert the constant first and then negate it
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					negate_three_address_consant(constant_binary_operation->operands.oir.constant_operand);

					//Multiply the existing constant by the address multiplier
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);

					//Add the offset, copy the second operand, and update the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 - 8
				 * 	leaq (, t4, 8), t7 
				 *
				 * 	Conceptually this is the same as:
				 * 		(t3 - 8) * 8
				 * 		t3 * 8 - 64
				 * 		-64 + t3 * 8
				 * 		-64(, t3, 8)
				 *
				 * 	Can become
				 * 	leaq 64(, t4, 8), t7 
				 */
				case ADDRESSING_MODE_INDEX_AND_SCALE: {
					//Convert the constant first and then negate it
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					negate_three_address_consant(constant_binary_operation->operands.oir.constant_operand);

					//Multiply the existing constant by the address multiplier
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);

					//Copy over the given offset, second operand and update the mode
					operands_to_combine->address_offset = constant_binary_operation->operands.oir.constant_operand;
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Case where we have:
				 * 	t4 <- t3 - 8
				 * 	leaq 72(, t4, 8), t7 
				 *
				 * 	Conceptually this is the same as:
				 * 		72 + (t3 - 8) * 8
				 * 		72 + t3 * 8 - 64
				 * 		8 + t3 * 8
				 * 		8(, t3, 8)
				 *
				 * 	Can become
				 * 	leaq 136(, t4, 8), t7 
				 */
				case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE: {
					//First force these both to i64's
					coerce_three_address_constant_to_given_type(constant_binary_operation->operands.oir.constant_operand, i64);
					coerce_three_address_constant_to_given_type(operands_to_combine->address_offset, i64);

					//Multiply the existing constant by the address multiplier, then subtract the given constant from it
					multiply_constant_by_raw_int64_value(constant_binary_operation->operands.oir.constant_operand, i64, operands_to_combine->address_multiplier);
					subtract_constants(operands_to_combine->address_offset, constant_binary_operation->operands.oir.constant_operand);

					//Copy the address operand over
					operands_to_combine->address_operand2 = constant_binary_operation->operands.oir.operand1;

					//The first statement is now useless
					delete_statement(constant_binary_operation);

					//Rebuilt the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				//Anything else we don't support so leave it as-is
				default:
					break;
			}

			break;
		}

		/**
		 * Anything else is an unsupported operation so we will not bother with it
		 */
		default:
			break;
	}
}


/**
 * Combine a lea operation with the second address operand. Note that all
 * equality has been determined by this point, so this helper exists only to do the work
 *
 * It can be assumed that the first instruction is the lea, and the second
 * is the addressing operation
 */
static inline void combine_lea_with_address_operand2(instruction_window_t* window, addressing_operands_side_t operand_side, u_int8_t* changed){
	//Extract for convenience
	instruction_t* lea_statement = window->instruction1;
	instruction_t* addressing_operation = window->instruction2;

	//Extract this for convenience
	addressing_operands_t* lea_operands = &(lea_statement->operands.oir.source_address_expression);

	/**
	 * Based on the side that's passed along to us, we'll either be using the
	 * source or destination operands
	 */
	addressing_operands_t* operands_to_combine = NULL;
	if(operand_side == ADDRESSING_OPERANDS_SIDE_SOURCE){
		operands_to_combine = &(addressing_operation->operands.oir.source_address_expression);
	} else {
		operands_to_combine = &(addressing_operation->operands.oir.destination_address_expression);
	}

	/**
	 * Go based on the addressing mode of the original addressing statement. Remember
	 * that everything we go on here is based on the above lea having it's assignee
	 * equal to the second address operand, which does limit our scope in ways
	 */
	switch(operands_to_combine->addressing_mode){
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
			switch(lea_operands->addressing_mode){
				/**
				 * Combine:
				 * 	t4 <- 5(t8)
				 * 	store 10(t5, t4) <- 5
				 *
				 * Into 
				 * 	store 15(t5, t8) <- 5
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//Add the two offsets together
					add_constants(operands_to_combine->address_offset, lea_operands->address_offset);

					//Replace the second address operand
					operands_to_combine->address_operand2 = lea_operands->address_operand2;

					//We can now scrap the lea
					delete_statement(lea_statement);

					//Rebuild around the addressing mode
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t4 <- (, t8, 8)
				 * 	store 10(t5, t4) <- 5
				 *
				 * Into 
				 * 	store 10(t5, t8, 8) <- 5
				 */
				case ADDRESSING_MODE_INDEX_AND_SCALE: {
					//Copy over the address multiplier and the second operand, and update the addressing mode
					operands_to_combine->address_multiplier = lea_operands->address_multiplier;
					operands_to_combine->address_operand2 = lea_operands->address_operand2;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;
					
					//Scrap the old lea
					delete_statement(lea_statement);

					//Rebuild the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}
					
				/**
				 * Combine:
				 * 	t4 <- 6(, t8, 8)
				 * 	store 10(t5, t4) <- 5
				 *
				 * Into 
				 * 	store 16(t5, t8, 8) <- 5
				 */
				case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE: {
					//Add the two offsets together
					add_constants(operands_to_combine->address_offset, lea_operands->address_offset);

					//Copy over the address multiplier and the second operand
					operands_to_combine->address_multiplier = lea_operands->address_multiplier;
					operands_to_combine->address_operand2 = lea_operands->address_operand2;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//Scrap the old lea
					delete_statement(lea_statement);

					//Rebuild the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Anything else is unsupported so move along
				 */
				default:
					break;
			}

			break;
		}

		case ADDRESSING_MODE_REGISTERS_ONLY: {
			switch(lea_operands->addressing_mode){
				/**
				 * Combine:
				 * 	t5 <- 4(t4)
				 * 	store (t3, t5) <- 5
				 *
				 * Into
				 * 	store 4(t3, t4) <- 5
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//Copy over the operands and update the addressing mode
					operands_to_combine->address_offset = lea_operands->address_offset;
					operands_to_combine->address_operand2 = lea_operands->address_operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;

					//Scrap the old lea
					delete_statement(lea_statement);

					//Rebuilt around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- (, t4, 8)
				 * 	store (t2, t5) <- 5
				 *
				 * Into:
				 * 	store (t2, t4, 8) <- 5
				 */
				case ADDRESSING_MODE_INDEX_AND_SCALE: {
					//Copy over the address multiplier and the second operand, and update the addressing mode
					operands_to_combine->address_multiplier = lea_operands->address_multiplier;
					operands_to_combine->address_operand2 = lea_operands->address_operand2;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_SCALE;
					
					//Scrap the old lea
					delete_statement(lea_statement);

					//Rebuild the window around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Combine:
				 * 	t5 <- 4(, t4, 8)
				 * 	store (t2, t5) <- 5
				 *
				 * Into:
				 * 	store 4(t2, t4, 8) <- 5
				 */
				case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE: {
					//Copy over the offset, multiplier and second operand, and update the mode
					operands_to_combine->address_offset = lea_operands->address_offset;
					operands_to_combine->address_multiplier = lea_operands->address_multiplier;
					operands_to_combine->address_operand2 = lea_operands->address_operand2;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//The old lea is now useless
					delete_statement(lea_statement);

					//Rebuild around the second addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}
				
				/**
				 * Anything else is unsupported so move along
				 */
				default:
					break;
			}

			break;
		}

		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
			switch(lea_operands->addressing_mode){
				/**
				 * Combine:
				 * 	t4 <- 5(t8)
				 * 	store 10(t3, t4, 8) <- 5
				 *
				 * Into:
				 * 	10 + t3 + (t8 + 5) * 8
				 * 	10 + t3 + t8 * 8 + 40
				 * 	50 + t3 + t8 * 8
				 * 	50(t3, t8, 8)
				 *
				 * 	store 50(t3, t8, 8) <- 5
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//First multiply the old offset constant by the multiplier
					multiply_constant_by_raw_int64_value(lea_operands->address_offset, i64, operands_to_combine->address_multiplier);

					//Now add the two values together
					add_constants(operands_to_combine->address_offset, lea_operands->address_offset);

					//Copy over the second address operand
					operands_to_combine->address_operand2 = lea_operands->address_operand1;

					//Delete the lea now
					delete_statement(lea_statement);

					//Rebuild around the address op
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Anything else is unsupported so move along
				 */
				default:
					break;
			}

			break;
		}

		case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
			switch(lea_operands->addressing_mode){
				/**
				 * Combine
				 * 	t5 <- 4(t4)
				 * 	store (t3, t5, 8) <- 5
				 *
				 * Into
				 * 	t3 + (4 + t4) * 8
				 * 	t3 + t4 * 8 + 32
				 * 	32 + t3 + t4 * 8
				 * 	32(t3, t4, 8)
				 *
				 * store 32(t3, t4, 8)
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//First multiply the existing offset by the multiplier
					multiply_constant_by_raw_int64_value(lea_operands->address_offset, i64, operands_to_combine->address_multiplier);

					//Copy over the address offset and second operand, and update the addressing mode
					operands_to_combine->address_offset = lea_operands->address_offset;
					operands_to_combine->address_operand2 = lea_operands->address_operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;

					//Scrap the old lea
					delete_statement(lea_statement);

					//Rebuild around the addressing mode operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Anything else is unsupported so move along
				 */
				default:
					break;
			}

			break;
		}

		case ADDRESSING_MODE_INDEX_AND_SCALE: {
			switch(lea_operands->addressing_mode){
				/**
				 * Combine:
				 * 	t5 <- 4(t4)
				 * 	store (, t5, 8) <- 5
				 *
				 * Into:
				 * 	(t4 + 4) * 8
				 * 	t4 * 8 + 32
				 * 	32(, t4, 8)
				 *
				 * 	store 32(, t4, 8)
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//First thing that we need to do is multiply the existing constant by the multiplier
					multiply_constant_by_raw_int64_value(lea_operands->address_offset, i64, operands_to_combine->address_multiplier);

					//Now copy over the offset and replace the addressing mode's second operand, and update the mode
					operands_to_combine->address_offset = lea_operands->address_offset;
					operands_to_combine->address_operand2 = lea_operands->address_operand1;
					operands_to_combine->addressing_mode = ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE;

					//Scrap the lea now
					delete_statement(lea_statement);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Anything else is unsupported so move along
				 */
				default:
					break;
			}

			break;
		}

		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE: {
			switch(lea_operands->addressing_mode){
				/**
				 * Combine:
				 * 	t5 <- 4(t4)
				 * 	store 16(, t5, 8) <- 5
				 *
				 * Into:
				 * 	16 + (t4 + 4) * 8
				 * 	16 + t4 * 8 + 32
				 * 	48(, t4, 8)
				 *
				 * 	store 32(, t4, 8)
				 */
				case ADDRESSING_MODE_OFFSET_ONLY: {
					//First thing that we need to do is multiply the existing constant by the multiplier
					multiply_constant_by_raw_int64_value(lea_operands->address_offset, i64, operands_to_combine->address_multiplier);

					//Add the now multiplied lea statement offset to the existing offset in the addressing operation
					add_constants(operands_to_combine->address_offset, lea_operands->address_offset);

					//Replace the second address operand
					operands_to_combine->address_operand2 = lea_operands->address_operand1;

					//Scrap the lea now
					delete_statement(lea_statement);

					//Rebuild around the addressing operation
					reconstruct_window(window, addressing_operation);
					*changed = TRUE;
					break;
				}

				/**
				 * Anything else is unsupported so move along
				 */
				default:
					break;
			}

			break;
		}
			
		/**
		 * Everything else is unsupported so we will just skip it
		 */
		default:
			break;
	}
}


/**
 * If we somehow end up with a lea statement that is of addressing mode BASE_ADDRESS_ONLY, it is no longer
 * useful as a lea statement and will instead be converted into a regular assignment expression. This helper
 * deals with NULL checking and does not assume that it's being provided with a LEA statement, so it can be used
 * freely
 */
static inline void convert_lea_statement_to_assignment_expression_if_appropriate(instruction_t* instruction, u_int8_t* changed){
	/**
	 * If it's NULL or not a lea then get out
	 */
	if(instruction == NULL || instruction->statement_type != THREE_ADDR_CODE_LEA_STMT){
		return;
	}

	/**
	 * If it's not a BASE_ADDRESS_ONLY addressing mode then it's also not of concern
	 */
	if(instruction->operands.oir.source_address_expression.addressing_mode != ADDRESSING_MODE_BASE_ADDRESS_ONLY){
		return;
	}

	/**
	 * Copy over the BASE_ADDRESS into the first operand, then wipe out the address operands and convert
	 * this into an assignment expression 
	 */
	instruction->operands.oir.operand1 = instruction->operands.oir.source_address_expression.address_operand1;
	instruction->operands.oir.source_address_expression = INITIALIZE_NULL_ADDRESS_OPERANDS;
	instruction->statement_type = THREE_ADDR_CODE_ASSN_STMT;

	//Flag as changed
	*changed = TRUE;
}


/**
 * Perform memory address remediations for a given instruction in our instruction window. This function
 * will update the changed value in the event that a change does occur
 */
static void perform_memory_address_remediations(instruction_window_t* window, instruction_t* instruction, u_int8_t* changed){
	/**
	 * If it's NULL then leave
	 */
	if(instruction == NULL){
		return;
	}

	//Check if we have any such cases for the first in the window
	switch(instruction->statement_type){
		case THREE_ADDR_CODE_ASSN_STMT:
		case THREE_ADDR_CODE_BIN_OP_STMT:
		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
		case THREE_ADDR_CODE_STORE_STATEMENT: {
			/**
			 * If have a value in operand1 *and* it's a memory address,
			 * we will need to remediate it
			 */
			if(instruction->operands.oir.operand1 != NULL){
				//If we have any memory addresses now is the time
				switch(instruction->operands.oir.operand1->variable_type){
					case VARIABLE_TYPE_MEMORY_ADDRESS:
					case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS:
						remediate_memory_address_variable_in_non_access_context(window, instruction);
						*changed = TRUE;
						break;

					default:
						break;
				}
			}
			
			break;
		}

		/**
		 * It is possible for a lea statement to have its address operand1
		 * be a memory address. If this is the case then we need to remediate it now
		 */
		case THREE_ADDR_CODE_LEA_STMT: {
			//Get a pointer to these for convenience
			addressing_operands_t* lea_operands = &(instruction->operands.oir.source_address_expression);

			if(lea_operands->address_operand1 != NULL){
				switch(lea_operands->address_operand1->variable_type){
					case VARIABLE_TYPE_MEMORY_ADDRESS:
					case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS:
						remediate_memory_address_variable_in_non_access_context(window, instruction);
						*changed = TRUE;
						break;

					default:
						break;
				}
			}

			break;
		}

		/**
		 * If we have an elaborative param offset calculation, now is the time
		 * where we will convert it into a constant assignment
		 */
		case THREE_ADDR_CODE_ELABORATIVE_PARAM_OFFSET: {
			convert_elaborative_param_offset_to_constant_assignment(instruction);

			*changed = TRUE;
			break;
		}

		//By default do nothing
		default:
			break;
	}
}


/**
 * If the given instruction a memory operand compatible binary operation?
 *
 * There are a few critera for this to be true:
 * 	1.) It must be one of the types of binary operations that support memory source operands(for
 * 		example, shifts don't count because they do not support it)
 * 	2.) There must be *no* converting moves required. If there are, then doing this work is actually
 * 		only going to make our lives more difficult in the end
 */
static inline u_int8_t is_instruction_memory_operand_compatible_binary_operation(instruction_t* instruction){
	//First disqualifier is this
	if(instruction == NULL || instruction->statement_type != THREE_ADDR_CODE_BIN_OP_STMT){
		return FALSE;
	}

	/**
	 * If the second operand is NULL, it means that we've already done the memory operand
	 * conversion. As such, we can just bail out because we cannot do this twice
	 */
	if(instruction->operands.oir.operand2 == NULL){
		return FALSE;
	}

	generic_type_t* type_operating_over;

	switch(instruction->op){
		/**
		 * Everything here is allowed to have a source operand
		 * that is from memory. We will also determine the operating
		 * type at this point 
		 */
		case MINUS:
		case PLUS:
		case STAR:
		case SINGLE_AND:
		case SINGLE_OR:
		case CARROT:
		case L_THAN:
		case L_THAN_OR_EQ:
		case G_THAN:
		case G_THAN_OR_EQ:
		case DOUBLE_EQUALS:
		case NOT_EQUALS:
		case F_SLASH:
		case MOD:
			type_operating_over = get_destination_type_for_binary_operation_instruction(instruction);
			break;

		default:
			return FALSE;
	}

	/**
	 * If we need to convert for op1 then we can't do this
	 */
	if(is_converting_move_required(type_operating_over, instruction->operands.oir.operand1->type) == TRUE){
		return FALSE;
	}

	/**
	 * Same story for operand2
	 */
	if(is_converting_move_required(type_operating_over, instruction->operands.oir.operand2->type) == TRUE){
		return FALSE;
	}

	//If we've survived to here then we at least know that the binary operation is compatible
	return TRUE;
}


/**
 * Is the given instruction a load operation that will *not* require a converting load? This is used
 * for determining if we are able to combine a load with a binary operation. If the load requires any
 * kind of converting move from the memory region to itself, we are immediately unable to do the combination
 */
static inline u_int8_t is_instruction_non_converting_load_operation(instruction_t* instruction){
	//First disqualifiers here
	if(instruction == NULL || instruction->statement_type != THREE_ADDR_CODE_LOAD_STATEMENT){
		return FALSE;
	}

	//Extract the two types that we'll need to compare
	generic_type_t* destination_type = instruction->operands.oir.assignee->type;
	generic_type_t* source_type = instruction->type_storage.memory_read_write_type;

	//If we need to do any conversions at all this will not work
	if(is_converting_move_required(destination_type, source_type) == TRUE){
		return FALSE;
	}

	return TRUE;
}


/**
 * Combine a given binary operation with a source operand load
 *
 * NOTE: It is assumed that, in the instruction window that is given,
 * instruction 1 will always be the load and instruction 2 will always
 * be the binary operation
 */
static inline void combine_binary_operation_with_source_operand_load(instruction_window_t* window){
	//Extract these for convenience
	instruction_t* load_operation = window->instruction1;
	instruction_t* binary_operation = window->instruction2;

	/**
	 * Step 1: Copy over all of the addressing information from the load
	 * operation over into the binary operation. 
	 */
	binary_operation->operands.oir.source_address_expression = load_operation->operands.oir.source_address_expression;

	/**
	 * Step 2: NULL out the old operand2 as it is no longer in use
	 */
	binary_operation->operands.oir.operand2 = NULL;

	/**
	 * Step 3: Flag that we are a "from memory" movement operation on the binary operation itself. This
	 * will flag to the selector/printer that we are expecting addressing info here
	 */
	binary_operation->memory_access_type = READ_FROM_MEMORY;

	/**
	 * Step 4: the type information here is just as important as it was for the original load. We will copy
	 * over what we are expecting to load out from here
	 */
	binary_operation->type_storage.memory_read_write_type = load_operation->type_storage.memory_read_write_type;

	/**
	 * Step 5: The load is now useless, so delete it and then rebuild the entire window around
	 * the binary operation
	 */
	delete_statement(load_operation);
	reconstruct_window(window, binary_operation);
}


/**
 * Is the given constant a so-called "rip-relative" constant? This is only the case for
 * floating point, strings and function constants
 */
static inline u_int8_t does_constant_require_rip_relative_load(three_addr_const_t* constant){
	switch(constant->const_type){
		case FUNC_CONST:
		case STR_CONST:
		case DOUBLE_CONST:
		case FLOAT_CONST:
			return TRUE;
		default:
			return FALSE;
	}
} 


/**
 * Simple helper that will add a local constant onto the cfg in the appropriate region
 *
 * This helper will also initialize the appropriate array if it is found to be null. This is
 * done so that we aren't allocating them all unnecessarily at the beginning
 */
static inline void add_local_constant_to_cfg(cfg_t* cfg, local_constant_t* local_constant){
	//Go based on what type it is
	switch(local_constant->local_constant_type){
		case LOCAL_CONSTANT_TYPE_F32:
			if(cfg->local_f32_constants.internal_array == NULL){
				cfg->local_f32_constants = dynamic_array_alloc();
			}

			dynamic_array_add(&(cfg->local_f32_constants), local_constant);

			break;

		case LOCAL_CONSTANT_TYPE_F64:
			if(cfg->local_f64_constants.internal_array == NULL){
				cfg->local_f64_constants = dynamic_array_alloc();
			}

			dynamic_array_add(&(cfg->local_f64_constants), local_constant);

			break;

		case LOCAL_CONSTANT_TYPE_STRING:
			if(cfg->local_string_constants.internal_array == NULL){
				cfg->local_string_constants = dynamic_array_alloc();
			}

			dynamic_array_add(&(cfg->local_string_constants), local_constant);

			break;

		case LOCAL_CONSTANT_TYPE_XMM128:
			if(cfg->local_xmm128_constants.internal_array == NULL){
				cfg->local_xmm128_constants = dynamic_array_alloc();
			}

			dynamic_array_add(&(cfg->local_xmm128_constants), local_constant);

			break;
	}
}


/**
 * Emit a three_addr_const_t value that is a local constant(.LCx) reference
 */
static inline three_addr_var_t* emit_string_local_constant(cfg_t* cfg, dynamic_string_t* string_value){
	//Create it and add it into the CFG
	local_constant_t* local_constant = string_local_constant_alloc(char_pointer, string_value);
	add_local_constant_to_cfg(cfg, local_constant);

	//Allocate and return the variable that holds this
	return emit_local_constant_temp_var(local_constant);
}


/**
 * Emit a three_addr_var_t value that is a local constant(.LCx) reference. This helper function
 * will also help us add the f32 constant to the function as a local function reference
 */
static inline three_addr_var_t* emit_f32_local_constant(cfg_t* cfg, float float_value){
	//Create it and add it to the CFG
	local_constant_t* local_constant = f32_local_constant_alloc(f32, float_value);
	add_local_constant_to_cfg(cfg, local_constant);

	//Allocate and return the variable that holds this
	return emit_local_constant_temp_var(local_constant);
}


/**
 * Emit a three_addr_var_t value that is a local constant(.LCx) reference. This helper function
 * will also help us add the f64 constant to the function as a local function reference
 */
static inline three_addr_var_t* emit_f64_local_constant(cfg_t* cfg, double double_value){
	//Create it and add it to the CFG
	local_constant_t* local_constant = f64_local_constant_alloc(f64, double_value);
	add_local_constant_to_cfg(cfg, local_constant);

	//Allocate and return the variable that holds this
	return emit_local_constant_temp_var(local_constant);
}


/**
 * By the time that we get to this point in the simplification flow, we are now ready to convert
 * all constants that need to be handled as local constants into local constants. This helper
 * function will perform the conversion and replace the "constant_operand" field with the appropriate
 * variable and update the instruction type as needed
 */
static void convert_OIR_constant_to_local_constant_if_required(instruction_t* instruction, u_int8_t* changed){
	/**
	 * If the instruction is NULL or it doesn't have a constant operand then there's
	 * no point in bothering here
	 */
	if(instruction == NULL || instruction->operands.oir.constant_operand == NULL){
		return;
	}

	/**
	 * Get a reference to the old constant. If it doesn't require a rip relative
	 * load then we can just leave out early
	 */
	three_addr_const_t* old_constant = instruction->operands.oir.constant_operand;
	if(does_constant_require_rip_relative_load(old_constant) == FALSE){
		return;
	}

	//Pointer to the result variable that we'll want eventually
	three_addr_var_t* result_variable = NULL;

	switch(old_constant->const_type){
		case FLOAT_CONST: {
			//Have this on hand for convenience
			float float_value = old_constant->constant_value.float_constant;

			/**
			 * For a floating point constant, if the value is 0 we can avoid all of this mess by emitting a PXOR clear
			 * instruction on a variable. That will allow us to avoid emitting a constant here if we don't need to. Let's
			 * first check if the constant value is 0 to see if that's a viable option. We do *not* count -0.0 in this
			 * because that would have the sign bit set
			 */
			if(float_value == 0.0f && is_f32_negative(float_value) == FALSE){
				/**
				 * We will now use a specialized IR instruction to clear this variable out. In reality
				 * this clearing will be a PXOR statement
				 */
				three_addr_var_t* cleared_var = emit_temp_var(f32);
				instruction_t* clear_instruction = emit_clear_instruction(cleared_var, 0);
				insert_instruction_before_given(clear_instruction, instruction);

				//This is the variable that we want to use
				result_variable = cleared_var;

			/**
			 * Otherwise it's not 0 so we'll need to emit a local constant and a rip offset
			 * load to get the value out
			 */
			} else {
				//Let's first see if it already exists
				local_constant_t* float_lc = get_f32_local_constant(&(cfg_reference->local_f32_constants), float_value);

				/**
				 * Either we have it already, in which case we just emit a var from it, or
				 * we emit it fresh as a new local constant and get a variable from that
				 */
				three_addr_var_t* float_lc_variable = NULL;
				if(float_lc == NULL){
					float_lc_variable = emit_f32_local_constant(cfg_reference, float_value);
				} else {
					float_lc_variable = emit_local_constant_temp_var(float_lc);
				}

				/**
				 * The result variable here will come from the rip offset load. We'll add the load in directly
				 * before the instruction that we're currently working with
				 */
				result_variable = emit_temp_var(f32);
				instruction_t* rip_offset_load = emit_load_rip_relative(result_variable, float_lc_variable, instruction_pointer_variable, f32, 0);
				insert_instruction_before_given(rip_offset_load, instruction);
			}

			break;
		}

		case DOUBLE_CONST: {
			//Have this on hand for convenience
			double double_value = old_constant->constant_value.double_constant;

			/**
			 * For a floating point constant, if the value is 0 we can avoid all of this mess by emitting a PXOR clear
			 * instruction on a variable. That will allow us to avoid emitting a constant here if we don't need to. Let's
			 * first check if the constant value is 0 to see if that's a viable option. We do *not* count -0.0 in this
			 * because that would have the sign bit set
			 */
			if(double_value == 0.0 && is_f64_negative(double_value) == FALSE){
				/**
				 * We will now use a specialized IR instruction to clear this variable out. In reality
				 * this clearing will be a PXOR statement
				 */
				three_addr_var_t* cleared_var = emit_temp_var(f64);
				instruction_t* clear_instruction = emit_clear_instruction(cleared_var, 0);
				insert_instruction_before_given(clear_instruction, instruction);

				//This is the variable that we want to use
				result_variable = cleared_var;

			/**
			 * Otherwise it's not 0 so we'll need to emit a local constant and a rip offset
			 * load to get the value out
			 */
			} else {
				//Let's first see if it already exists
				local_constant_t* double_lc = get_f64_local_constant(&(cfg_reference->local_f64_constants), double_value);

				/**
				 * Either we have it already, in which case we just emit a var from it, or
				 * we emit it fresh as a new local constant and get a variable from that
				 */
				three_addr_var_t* double_lc_variable = NULL;
				if(double_lc == NULL){
					double_lc_variable = emit_f64_local_constant(cfg_reference, double_value);
				} else {
					double_lc_variable = emit_local_constant_temp_var(double_lc);
				}

				/**
				 * The result variable here will come from the rip offset load. We'll add the load in directly
				 * before the instruction that we're currently working with
				 */
				result_variable = emit_temp_var(f64);
				instruction_t* rip_offset_load = emit_load_rip_relative(result_variable, double_lc_variable, instruction_pointer_variable, f64, 0);
				insert_instruction_before_given(rip_offset_load, instruction);
			}

			break;
		}

		case STR_CONST: {
			//First let's see if we can find it already
			local_constant_t* string_local_constant = get_string_local_constant(&(cfg_reference->local_string_constants), old_constant->constant_value.string_constant.string);

			/**
			 * Now based on whether or not this local constant exists, we'll either create and add it here or emit a 
			 * brand new one. Either way we'll end up with a proper local constant variable
			 */
			three_addr_var_t* string_lc_variable = NULL;
			if(string_local_constant == NULL){
				string_lc_variable = emit_string_local_constant(cfg_reference, &(old_constant->constant_value.string_constant));
			} else {
				string_lc_variable = emit_local_constant_temp_var(string_local_constant);
			}

			/**
			 * The result variable is a pointer that will come from a lea rip relative calculation
			 */
			result_variable = emit_temp_var(char_pointer);
			instruction_t* rip_offset_load = emit_lea_rip_relative_constant(result_variable, string_lc_variable, instruction_pointer_variable, 0);
			insert_instruction_before_given(rip_offset_load, instruction);

			break;
		}

		case FUNC_CONST: {
			/**
			 * For a function constant all we need to do is emit a rip relative lea(not load) using the function
			 * name which comes to us in the constant record
			 */
			three_addr_var_t* func_pointer = emit_function_pointer_temp_var(old_constant->constant_value.function_constant);
			result_variable = emit_temp_var(old_constant->type);
			instruction_t* rip_relative_load = emit_lea_rip_relative_constant(result_variable, func_pointer, instruction_pointer_variable, 0);
			insert_instruction_before_given(rip_relative_load, instruction);

			break;
	 	}

		default: {
			fprintf(stderr, "Fatal internal compiler error: unrecognized constant type detected\n");
			exit(1);
	 	}
	}

	/**
	 * Now that we have the variable resulting from the load(f32, f64) or lea address(string, func const),
	 * we can go through and update the original instruction accordingly. Remember that this can only ever
	 * come from the "constant operand", so only instructions that have that can be impacted. Some instructions
	 * (like bin_op_with_const) will need to have their codes changed
	 */
	instruction->operands.oir.constant_operand = NULL;

	switch(instruction->statement_type){
		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
			instruction->statement_type = THREE_ADDR_CODE_BIN_OP_STMT;
			instruction->operands.oir.operand2 = result_variable;
			break;

		case THREE_ADDR_CODE_ASSN_CONST_STMT:
			instruction->statement_type = THREE_ADDR_CODE_ASSN_STMT;
			instruction->operands.oir.operand1 = result_variable;
			break;

		case THREE_ADDR_CODE_TEST_IF_NOT_ZERO_STMT:
			instruction->operands.oir.operand1 = result_variable;
			break;

		case THREE_ADDR_CODE_STORE_STATEMENT:
			instruction->operands.oir.operand1 = result_variable;
			break;
		
		case THREE_ADDR_CODE_CONDITIONAL_MOVEMENT_STMT:
			instruction->operands.oir.operand2 = result_variable;
			break;

		default:
			break;
	}

	/**
	 * Flag this as a change. Specifically do *NOT* reconstruct the window after doing this
	 * because we want to go in sequential order, and rebuilding the window would mess
	 * that up
	 */
	*changed = TRUE;
}


/**
 * Perform instruction canonicalization on eligible three address code statements. We will
 * cannocalize an instruction by reorienting the operands(if applicable) so that they are
 * in a predictable order. This will assist in GVN as we may recognize more operations
 * that are the exact same
 *
 * ORDERING RULES:
 * 	1.) Temporary variables always come last after non-temps
 * 		Example: t4 <- t5 + x_1 =====> t4 <- x_1 + t5
 * 	2.) Temporary/non-temporary variables are ordered by variable ID
 * 		Example: t4 <- t3 + t1 =====> t4 <- t1 + t3
 */
static u_int8_t canonicalize_instruction(instruction_t* instruction){
	/**
	 * NULL instruction/not a binary operation, we don't care so leave
	 */
	if(instruction == NULL || instruction->statement_type != THREE_ADDR_CODE_BIN_OP_STMT){
		return FALSE;
	}

	/**
	 * Some binary operation instructions already have been canonicalized by default if they've
	 * had a load instruction merged into them. Nothing more to do here
	 */
	if(instruction->memory_access_type == READ_FROM_MEMORY){
		return FALSE;
	}

	/**
	 * Get the operand type out. This will be important in determining if we can or cannot move things
	 * around. We'll also extract both operands as well
	 */
	generic_type_t* operand_type = get_destination_type_for_binary_operation_instruction(instruction);
	three_addr_var_t* operand1 = instruction->operands.oir.operand1;
	three_addr_var_t* operand2 = instruction->operands.oir.operand2;

	/**
	 * One final check - if this operation is not commutative over this type, then
	 * there is nothing that we're able to do to rearrange things so leave now
	 */
	if(is_binary_operator_commutative(instruction->op, operand_type) == FALSE){
		return FALSE;
	}

	/**
	 * Case 1: operand1 is a temp var and operand 2 is not. Rule 1 states that:
	 * 	1.) Temporary variables always come last after non-temps
	 * 		Example: t4 <- t5 + x_1 =====> t4 <- x_1 + t5
	 * We will reorder here
	 */
	if(operand1->variable_type == VARIABLE_TYPE_TEMP && operand2->variable_type != VARIABLE_TYPE_TEMP){
		instruction->operands.oir.operand1 = operand2;
		instruction->operands.oir.operand2 = operand1;
		return TRUE;
	}

	/**
	 * Case 2: operand 1's variable identifier is higher than operand 2's. Rule 2
	 * states that:
	 * 	2.) Temporary/non-temporary variables are ordered by variable ID
	 * 		Example: t4 <- t3 + t1 =====> t4 <- t1 + t3
	 * We will reorder here
	 */
	if(operand1->variable_id > operand2->variable_id){
		instruction->operands.oir.operand1 = operand2;
		instruction->operands.oir.operand2 = operand1;
		return TRUE;
	}

	/**
	 * If we get here then the instruction was fine
	 */
	return FALSE;
}


/**
 * The pattern optimizer takes in a window and performs hyperlocal optimzations
 * on passing instructions. If we do end up deleting instructions, we'll need
 * to take care with how that affects the window that we take in
 */
static u_int8_t simplify_window(instruction_window_t* window){
	//By default, we didn't change anything
	u_int8_t changed = FALSE;

	/**
	 * Let's perform some quick checks. If we see a window where the first instruction
	 * is NULL or the second one is NULL, there's nothing we can do. We'll just leave in this
	 * case
	 */
	if(window->instruction1 == NULL || window->instruction2 == NULL){
		return changed;
	}

	/**
	 * Lea statement conversions - if we have a lea statement that is of addressing
	 * mode BASE_ADDRESS_ONLY, then it is effectively useless and will be converted
	 * into an assignment expression
	 */
	convert_lea_statement_to_assignment_expression_if_appropriate(window->instruction1, &changed);
	convert_lea_statement_to_assignment_expression_if_appropriate(window->instruction2, &changed);
	convert_lea_statement_to_assignment_expression_if_appropriate(window->instruction3, &changed);

	/**
	 * Memory address rememediation - if we have non store/load
	 * instructions and we want to remediate their memory addresses,
	 * we can come through here and do so now. These may be situations
	 * where we are not doing any kind of storing or loading, but instead
	 * pointer arithmetic or grabbing memory addresses. We know for a fact
	 * that the "op1" is always going to be the memory address
	 */
	perform_memory_address_remediations(window, window->instruction1, &changed);
	perform_memory_address_remediations(window, window->instruction2, &changed);
	perform_memory_address_remediations(window, window->instruction3, &changed);

	/**
	 * Constant to local constant conversion - some constants(these would always
	 * be in constant_operand) are not actually represented raw in assembly. A perfect
	 * example of this is float and double consts, which are really represented
	 * using local constant(.LCx) values in the .readonly section of the generated
	 * binary. As part of the simplification process, we will go through and lower
	 * any constant that fits that category now
	 */
	convert_OIR_constant_to_local_constant_if_required(window->instruction1, &changed);
	convert_OIR_constant_to_local_constant_if_required(window->instruction2, &changed);
	convert_OIR_constant_to_local_constant_if_required(window->instruction3, &changed);

	/**
	 * For binary operations specifically, we want to "canonicalize" them. This means
	 * that we want a certain operand ordering to be guaranteed(ours is ascending by
	 * variable ID). We will do that nwo for all binary operation instructions
	 */
	changed |= canonicalize_instruction(window->instruction1);
	changed |= canonicalize_instruction(window->instruction2);
	changed |= canonicalize_instruction(window->instruction3);

	/**
	 * ================== CONSTANT ASSINGNMENT FOLDING ==========================
	 *
	 * If we see something like this
	 * t2 <- 0x8
	 * x0 <- t2
	 *
	 * We can "fold" to result in:
	 * x0 <- 0x8
	 * 
	 * This will also result in the deletion of the first statement
	 *
	 * This also works with store statements
	 */

	//If we see a constant assingment first and then we see a an assignment
	if(window->instruction1->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT
		&& window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP 
		&& get_use_count_for_variable(window->instruction1->operands.oir.assignee) <= 1
		&& window->instruction2 != NULL
		&& window->instruction2->statement_type == THREE_ADDR_CODE_ASSN_STMT 
		&& variables_equal(window->instruction1->operands.oir.assignee, window->instruction2->operands.oir.operand1) == TRUE){

		//Grab this out for convenience
		instruction_t* constant_assignment = window->instruction1;
		instruction_t* assign_operation = window->instruction2;

		//Now we'll modify this to be an assignment const statement
		assign_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;

		//Modify the type of the assignment
		assign_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

		//Completely scrap this variable
		assign_operation->operands.oir.operand1 = NULL;

		//Once we've done this, the first statement is entirely useless
		delete_statement(constant_assignment);

		//Once we've deleted the statement, we'll need to completely rewire the block
		reconstruct_window(window, assign_operation);
	
		//Whatever happened here, we did change something
		changed = TRUE;
	}

	/**
	 * --------------------- Folding constant assignments in arithmetic expressions ----------------
	 *  In cases where we have a binary operation that is not a BIN_OP_WITH_CONST, but after simplification
	 *  could be, we want to eliminate unnecessary register pressure by having consts directly in the arithmetic expression 
	 */
	if(window->instruction2 != NULL 
		&& window->instruction2->statement_type == THREE_ADDR_CODE_BIN_OP_STMT
		&& window->instruction1->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT){
		//Extract these two for convenience
		instruction_t* constant_assignment = window->instruction1;
		instruction_t* binary_operation = window->instruction2;

		//Is the variable in instruction 1 temporary *and* the same one that we're using in instruction2? Let's check.
		if(constant_assignment->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
			&& get_use_count_for_variable(constant_assignment->operands.oir.assignee) <= 1
			&& variables_equal(constant_assignment->operands.oir.assignee, binary_operation->operands.oir.operand2) == TRUE){

			//Let's mark that this is now a binary op with const statement
			binary_operation->statement_type = THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT;

			//Scrapt the old op2
			binary_operation->operands.oir.operand2 = NULL;

			//Replace it with what we had prior
			binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;

			//We can now delete the very first statement
			delete_statement(constant_assignment);

			//Reconstruct appropriately based on what we're using
			if(binary_operation->previous_statement != NULL){
				reconstruct_window(window, binary_operation->previous_statement);
			} else {
				reconstruct_window(window, binary_operation);
			}

			//This does count as a change
			changed = TRUE;
		}
	}

	/**
	 * Do the exact same thing now with instructions 1 & 3
	 */
	if(window->instruction3 != NULL 
		&& window->instruction3->statement_type == THREE_ADDR_CODE_BIN_OP_STMT
		&& window->instruction1->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT){
		//Extract these two for convenience
		instruction_t* constant_assignment = window->instruction1;
		instruction_t* binary_operation = window->instruction3;

		//Is the variable in instruction 1 temporary *and* the same one that we're using in instruction2? Let's check.
		if(constant_assignment->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
			&& get_use_count_for_variable(constant_assignment->operands.oir.assignee) <= 1
			&& variables_equal(constant_assignment->operands.oir.assignee, binary_operation->operands.oir.operand2) == TRUE){

			//Let's mark that this is now a binary op with const statement
			binary_operation->statement_type = THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT;

			//Scrap the old op2
			binary_operation->operands.oir.operand2 = NULL;

			//Replace it with what we had prior
			binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;

			//We can now delete the very first statement
			delete_statement(constant_assignment);

			//Reconstruct appropriately based on what we're using
			if(binary_operation->previous_statement != NULL){
				reconstruct_window(window, binary_operation->previous_statement);
			} else {
				reconstruct_window(window, binary_operation);
			}

			//This does count as a change
			changed = TRUE;
		}
	}

	/**
	 * ================= Handling pure constant operations ========================
	 * t27 <- 5
	 * t27 <- t27 (+/-/star(*)) 68
	 *
	 * Can become: t27 <- 340
	 */
	if(window->instruction2 != NULL
		&& window->instruction1->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT 
		&& window->instruction2->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT
		&& binary_operator_valid_for_inplace_constant_match(window->instruction2->op) == TRUE
		&& window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
		&& variables_equal(window->instruction2->operands.oir.operand1, window->instruction1->operands.oir.assignee) == TRUE){

		//Extract these two for convenience
		instruction_t* constant_assignment = window->instruction1;
		instruction_t* binary_operation = window->instruction2;

		switch(binary_operation->op){
			case STAR:
				multiply_constants(binary_operation->operands.oir.constant_operand, constant_assignment->operands.oir.constant_operand);
				break;

			case PLUS:
				add_constants(binary_operation->operands.oir.constant_operand, constant_assignment->operands.oir.constant_operand);
				break;
			
			/**
			 * Not commutative, so we need to overwrite the first constand then replace it in the
			 * binary operation instead of doing it inplace
			 */
			case MINUS:
				subtract_constants(constant_assignment->operands.oir.constant_operand, binary_operation->operands.oir.constant_operand);
				binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;
				break;

			/**
			 * Not commutative, so we need to overwrite the first constand then replace it in the
			 * binary operation instead of doing it inplace
			 */
			case L_SHIFT:
				left_shift_constants(constant_assignment->operands.oir.constant_operand, binary_operation->operands.oir.constant_operand);
				binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;
				break;

			/**
			 * Not commutative, so we need to overwrite the first constand then replace it in the
			 * binary operation instead of doing it inplace
			 */
			case R_SHIFT:
				right_shift_constants(constant_assignment->operands.oir.constant_operand, binary_operation->operands.oir.constant_operand);
				binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;
				break;

			//Unreachable - just so the compiler won't complain
			default:
				break;
		}

		//Wipe the old operand out
		binary_operation->operands.oir.operand1 = NULL;

		//The old binary operation is now simply an assign const statement
		binary_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

		//Now useless so delete it
		delete_statement(constant_assignment);

		//Reconstruct the window with the binary operation as the start
		reconstruct_window(window, binary_operation);

		//This counts as a change
		changed = TRUE;
	}

	/**
	 * Now do the exact same thing here but do it with instructions 2 & 3 if able to
	 */
	if(window->instruction3 != NULL
		&& window->instruction2->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT 
		&& window->instruction3->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT
		&& binary_operator_valid_for_inplace_constant_match(window->instruction3->op) == TRUE
		&& window->instruction2->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
		&& variables_equal(window->instruction3->operands.oir.operand1, window->instruction2->operands.oir.assignee) == TRUE){

		//Extract these two for convenience
		instruction_t* constant_assignment = window->instruction2;
		instruction_t* binary_operation = window->instruction3;

		switch(binary_operation->op){
			case STAR:
				multiply_constants(binary_operation->operands.oir.constant_operand, constant_assignment->operands.oir.constant_operand);
				break;

			case PLUS:
				add_constants(binary_operation->operands.oir.constant_operand, constant_assignment->operands.oir.constant_operand);
				break;
			
			/**
			 * Not commutative, so we need to overwrite the first constand then replace it in the
			 * binary operation instead of doing it inplace
			 */
			case MINUS:
				subtract_constants(constant_assignment->operands.oir.constant_operand, binary_operation->operands.oir.constant_operand);
				binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;
				break;

			/**
			 * Not commutative, so we need to overwrite the first constand then replace it in the
			 * binary operation instead of doing it inplace
			 */
			case L_SHIFT:
				left_shift_constants(constant_assignment->operands.oir.constant_operand, binary_operation->operands.oir.constant_operand);
				binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;
				break;

			/**
			 * Not commutative, so we need to overwrite the first constand then replace it in the
			 * binary operation instead of doing it inplace
			 */
			case R_SHIFT:
				right_shift_constants(constant_assignment->operands.oir.constant_operand, binary_operation->operands.oir.constant_operand);
				binary_operation->operands.oir.constant_operand = constant_assignment->operands.oir.constant_operand;
				break;

			//Unreachable - just so the compiler won't complain
			default:
				break;
		}

		//Wipe the old operand out
		binary_operation->operands.oir.operand1 = NULL;

		//The old binary operation is now simply an assign const statement
		binary_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

		//Now useless so delete it
		delete_statement(constant_assignment);

		//Reconstruct the window with the binary operation as the start
		reconstruct_window(window, binary_operation);

		//This counts as a change
		changed = TRUE;
	}


	/**
	 * --------------------- Redundnant copying elimination with loads ------------------------------------
	 *  Let's now fold redundant copies. Here is an example of a redundant copy
	 * 	load t10 <- x_2
	 * 	t11 <- t10
	 *
	 * This can be folded into simply:
	 * load t11 <- x_2
	 */
	//If we have two consecutive assignment statements
	if(window->instruction2 != NULL 
		&& window->instruction2->statement_type == THREE_ADDR_CODE_ASSN_STMT 
		&& window->instruction1->statement_type == THREE_ADDR_CODE_LOAD_STATEMENT){
		//Grab these out for convenience
		instruction_t* load = window->instruction1;
		instruction_t* move = window->instruction2;
		
		//If the variables are temp and the first one's assignee is the same as the second's op1, we can fold
		if(load->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP 
			&& variables_equal(load->operands.oir.assignee, move->operands.oir.operand1) == TRUE
			&& get_use_count_for_variable(load->operands.oir.assignee) <= 1){

			//The load's assignee now is the move's assignee
			load->operands.oir.assignee = move->operands.oir.assignee;

			//The second move is now useless
			delete_statement(move);

			//Reconstruct our window based around the load
			reconstruct_window(window, load);
				
			//Regardless of what happened, we did see a change here
			changed = TRUE;
		}
	}


	/**
	 * -------------------------- Simplifying op1 temp assignments ----------------------------------
	 * If we have a binary operation that is preceeded directly by a temp assignment, and that temp
	 * assignment matches the first operand, we can replace the first operand with the value from
	 * that temp assignment. This only happens when there is no gap between the two instructions,
	 * because it means that said temp assignment has no effect and can be removed
	 *
	 * t3 <- x_0
	 * y <- t3 + x_1 
	 *
	 * can become
	 * y <- x_0 + x_1 
	 */
	if(window->instruction2 != NULL
		&& window->instruction2->statement_type == THREE_ADDR_CODE_BIN_OP_STMT
		&& window->instruction1->statement_type == THREE_ADDR_CODE_ASSN_STMT
		&& window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
		&& variables_equal(window->instruction1->operands.oir.assignee, window->instruction2->operands.oir.operand1) == TRUE
		&& window->instruction1->cannot_be_combined == FALSE){

		//Just replace and bump the use count
		window->instruction2->operands.oir.operand1 = window->instruction1->operands.oir.operand1;
		increment_use_count_for_variable(window->instruction2->operands.oir.operand2);

		/**
		 * Flag that this is changed. We do not need to bother deleting the assignment
		 * because there will be a mark and sweep pass after this that will
		 * pick up and delete the assignment after we're done here
		 */
		reconstruct_window(window, window->instruction2);
		changed = TRUE;
	}

	/**
	 * --------------------- Simplifying binary operations with non-constants ----------------------
	 * If we have binary operations that are non-constant, there is still a chance that we're able
	 * to simplify things here. 
	 *
	 * Addition:
	 * 	t4 <- x + x
	 * 	t4 <- x * 2
	 *
	 * Subtraction
	 * 	t4 <- x - x
	 * 	t4 <- 0
	 *
	 * XOR
	 * 	t4 <- x ^ x
	 * 	t4 <- 0
	 *
	 * AND 
	 * 	t4 <- x & x
	 * 	t4 <- x
	 *
	 * OR 
	 *  t4 <- x | x
	 *  t4 <- x
	 *
	 *
	 * NOTE: if we have an assignee that is flagged as setting condition codes, we specifically
	 * will not perform this optimization and we'll let other areas handle it
	 */
	if(window->instruction1->statement_type == THREE_ADDR_CODE_BIN_OP_STMT
		&& window->instruction1->operands.oir.assignee->sets_cc == FALSE
		&& variables_equal(window->instruction1->operands.oir.operand1, window->instruction1->operands.oir.operand2) == TRUE){
		//Grab this out
		instruction_t* binary_operation = window->instruction1; 

		//We will also need the result type, especially for float determination
		generic_type_t* result_type = get_destination_type_for_binary_operation_instruction(binary_operation);

		// The binary operation determines the optimization
		switch(binary_operation->op){
			/**
			 * For plus, if we have a floating point computation type we aren't
			 * going to be able to simplify this like we want because floating point
			 * addition and multiplying by 2 are not exactly the same. As such we're
			 * only doing this if we have a non floating point computation type
			 */
			case PLUS: {
				if(IS_FLOATING_POINT(result_type) == FALSE){
					//Emit the 2 for our doubling operation
					three_addr_const_t* simplification_constant = emit_direct_integer_or_char_constant(2, result_type);
					
					//Op2 is no longer needed
					binary_operation->operands.oir.operand2 = NULL;

					//This is now a BIN_OP_WITH_CONST
					binary_operation->statement_type = THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT;

					//Throw the constant in
					binary_operation->operands.oir.constant_operand = simplification_constant;

					//The op is multiplication
					binary_operation->op = STAR;

					//This does count as a change
					changed = TRUE;
				}
				break;
			}

			/**
			 * For minus, if we have a floating point computation type
			 * we are not able to make this into 0 because floating point
			 * subtraction may not truly result in 0. As such we will only
			 * take this step if we do *not* have floating points
			 */
			case MINUS: {
				if(IS_FLOATING_POINT(result_type) == FALSE){
					//Spit out the 0 constant to use here
					three_addr_const_t* simplification_constant = emit_direct_integer_or_char_constant(0, result_type);

					//Remove these two operands
					binary_operation->operands.oir.operand1 = NULL;
					binary_operation->operands.oir.operand2 = NULL;

					//Remove the opcode to avoid confusion
					binary_operation->op = BLANK;

					//This is a const assignment
					binary_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

					//And throw the simplification constant in
					binary_operation->operands.oir.constant_operand = simplification_constant;
					
					//This is a change
					changed = TRUE;
				}

				break;
			}

			/**
			 * Any number "xor'd" with itself will always be 0 due to the 
			 * xor property. As such we can replace this entire operation with
			 * an assignment of a zero constant. These will only ever be integers
			 * so we don't need to worry about anything regarding floating point here
			 */
			case CARROT: {
				//Get out our 0 constant
				three_addr_const_t* simplification_constant = emit_direct_integer_or_char_constant(0, result_type);

				//Remove these variables
				binary_operation->operands.oir.operand1 = NULL;
				binary_operation->operands.oir.operand2 = NULL;

				//Avoid any confusion with the op as well
				binary_operation->op = BLANK;

				//Now we will convert this into our assignment operation
				binary_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;
				binary_operation->operands.oir.constant_operand = simplification_constant;

				//This is a change
				changed = TRUE;
				break;
			}

			/**
			 * Any number bitwise and'd/or'd with itself is just going to return that exact
			 * same number so we can skip the and part entirely. These will only
			 * ever be integers so we don't need to worry about anything regarding
			 * floating point here
			 */
			case SINGLE_AND:
			case SINGLE_OR: {
				//Delete the second operand
				binary_operation->operands.oir.operand2 = NULL;

				//Avoid confusion by clearing out the operator
				binary_operation->op = BLANK;

				//Change this over into a pure assignment
				binary_operation->statement_type = THREE_ADDR_CODE_ASSN_STMT;

				break;
			}

			/**
			 * For logical AND, if two things are the same then the
			 * logical and result is just one
			 */
			case DOUBLE_AND:
			case DOUBLE_OR: {
				//Hang onto the actual assignee
				three_addr_var_t* final_assignee = binary_operation->operands.oir.assignee;

				//Get rid of the second operand and the op
				binary_operation->operands.oir.operand2 = NULL;
				binary_operation->op = BLANK;

				//Turn this into a test to see if op1 is 0 or not, that's all we need
				binary_operation->statement_type = THREE_ADDR_CODE_TEST_IF_NOT_ZERO_STMT;

				//Emit a temporary assignee for the test not zero
				binary_operation->operands.oir.assignee = emit_temp_var(u8);

				/**
				 * Since we aren't setting condition codes, we need to emit a setne statement
				 * as well as an assignment over to the actual assignee for this to work
				 */
				instruction_t* setne = emit_setne_code(emit_temp_var(u8), binary_operation->operands.oir.assignee);

				//This goes in right after our assignee
				insert_instruction_after_given(setne, binary_operation);

				//Now we'll need a final assignment
				instruction_t* final_assignment = emit_assignment_instruction(final_assignee, setne->operands.oir.assignee, binary_operation->line_number);

				//This goes in after our other statement
				insert_instruction_after_given(final_assignment, setne);

				//Rebuild the entire window around this
				reconstruct_window(window, final_assignment);

				//This is a change
				changed = TRUE;
				break;
			}

			/**
			 * x == x / x >= x / x <= x is always true, so we will turn this into a
			 * 1 *if* we see that it is not relied on for setting
			 * condition codes. In reality we should never get here
			 * if it does, but we need to take the precaution
			 */
			case DOUBLE_EQUALS:
			case G_THAN_OR_EQ:
			case L_THAN_OR_EQ: {
				//Spit the constant out
				three_addr_const_t* simplification_constant = emit_direct_integer_or_char_constant(1, result_type);

				//Remove these variables
				binary_operation->operands.oir.operand1 = NULL;
				binary_operation->operands.oir.operand2 = NULL;

				//Avoid any confusion with the op as well
				binary_operation->op = BLANK;

				//Convert this into a regular assignment
				binary_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;
				binary_operation->operands.oir.constant_operand = simplification_constant;

				//This is a change
				changed = TRUE;
				break;
			}

			/**
			 * x != x / x < x / x > x is always false, so we will turn this into a
			 * 0 *if* we see that it is not relied on for setting
			 * condition codes. In reality we should never get here
			 * if it does, but we need to take the precaution
			 */
			case NOT_EQUALS:
			case G_THAN:
			case L_THAN: {
				//Spit the constant out
				three_addr_const_t* simplification_constant = emit_direct_integer_or_char_constant(0, result_type);

				//Remove these variables
				binary_operation->operands.oir.operand1 = NULL;
				binary_operation->operands.oir.operand2 = NULL;

				//Avoid any confusion with the op as well
				binary_operation->op = BLANK;

				//Convert this into a regular assignment
				binary_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;
				binary_operation->operands.oir.constant_operand = simplification_constant;

				//This is a change
				changed = TRUE;
				break;
			}

			/**
			 * By default we can't do anything so we'll need to just break out
			 */
			default:
				break;
		}
	}

	/**
	 * ================== Simplifying Consecutive Binary Operation with Constant statements ==============
	 * Here is an example:
	 * t2 <- arr_0 + 24
	 * t4 <- t2 + 4
	 * 
	 * We could turn this into
	 * t4 <- arr_0 + 28
	 *
	 * There are several other combos that we may have with different kinds of operations, that we will explore here
	 */
	if(is_instruction_binary_operation_with_const(window->instruction1) == TRUE
		&& is_instruction_binary_operation_with_const(window->instruction2) == TRUE
		&& variables_equal(window->instruction1->operands.oir.assignee, window->instruction2->operands.oir.operand1) == TRUE){
		//Extract these both for convenience
		instruction_t* first = window->instruction1;
		instruction_t* second = window->instruction2;

		/**
		 * First switch based on the second operations operand, then further breakdown
		 * by the first operand internally
		 */
		switch(second->op){
			case PLUS: {
				switch(first->op){
					/**
					 * Combine:
					 * 	t5 <- t4 + 8
					 * 	t6 <- t5 + 7
					 *
					 * 	t6 <- t4 + 8 + 7
					 * 	t6 <- t4 + 15
					 */
					case PLUS: {
						//Add the two constants together
						add_constants(second->operands.oir.constant_operand, first->operands.oir.constant_operand);
						
						//Replace operand1 in the second equation
						second->operands.oir.operand1 = first->operands.oir.operand1;

						//First statement is now useless *if* we had a temp var
						if(window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP){
							delete_statement(first);
						}

						//Rebuild around the second
						reconstruct_window(window, second);

						changed = TRUE;
						break;
					}

					/**
					 * Combine:
					 * 	t5 <- t4 - 8
					 * 	t6 <- t5 + 7
					 *
					 * 	t6 <- t4 - 8 + 7
					 * 	t6 <- t4 + -1 
					 */
					case MINUS: {
						//Subtract the two constants
						subtract_constants(second->operands.oir.constant_operand, first->operands.oir.constant_operand);
						
						//Replace operand1 in the second equation
						second->operands.oir.operand1 = first->operands.oir.operand1;

						//First statement is now useless *if* we had a temp var
						if(window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP){
							delete_statement(first);
						}

						//Rebuild around the second
						reconstruct_window(window, second);

						changed = TRUE;
						break;
					}
					
					/**
					 * Another unsupported case that we don't handle so we'll skip
					 */
					default:
						break;
				}

				break;
			}
				
			case MINUS: {
				switch(first->op){
					/**
					 * Combine:
					 * 	t5 <- t4 - 8
					 * 	t6 <- t5 + 7
					 *
					 * 	t6 <- t4 - 8 + 7
					 * 	t6 <- t4 - 1
					 */
					case PLUS: {
						//Now that we've negated it, we can add it to the second address offset
						subtract_constants(second->operands.oir.constant_operand, first->operands.oir.constant_operand);

						//Replace operand1 with the first instructions'
						second->operands.oir.operand1 = first->operands.oir.operand1;

						//First statement is now useless *if* we had a temp var
						if(window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP){
							delete_statement(first);
						}

						//Rebuild around the second
						reconstruct_window(window, second);

						changed = TRUE;
						break;
					}

					/**
					 * Combine:
					 * 	t5 <- t4 - 8
					 * 	t6 <- t5 - 7
					 *
					 * 	t6 <- t4 - 7 - 8
					 * 	t6 <- t4 - 15
					 */
					case MINUS: {
						//First thing that we'll do is negate these both
						negate_three_address_consant(second->operands.oir.constant_operand);

						//Now we'll add them both here
						subtract_constants(second->operands.oir.constant_operand, first->operands.oir.constant_operand);

						//Replace operand1 with the first instruction's
						second->operands.oir.operand1 = first->operands.oir.operand1;

						/**
						 * If the result is negative, we'll keep this as a minus and negate one last time. 
						 * If it's positive, we'll make this a plus
						 */
						if(is_constant_value_positive(second->operands.oir.constant_operand)){
							second->op = PLUS;
						} else {
							negate_three_address_consant(second->operands.oir.constant_operand);
							second->op = MINUS;
						}

						//First statement is now useless *if* we had a temp var
						if(window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP){
							delete_statement(first);
						}

						//Rebuild around the second
						reconstruct_window(window, second);

						changed = TRUE;
						break;
					}

					/**
					 * Another unsupported case that we don't handle so we'll skip
					 */
					default:
						break;
				}

				break;
			}

			/**
			 * Some unsupported use case, we'll just bail out
			 */
			default:
				break;
		}
	}

	/**
	 * ------------------ Converting adjacent binary operations into LEA statements ----------------------------------
	 * If we have two adjacent binary operations where one is a bin_op_with_const
	 * and one is a plain bin_op, there may be chances for us to convert them
	 * into lea statements
	 *
	 * Example:
	 * t20 <- t19 + t18
	 * t21 <- t20 + 4
	 *
	 * Can become
	 * t21 <- 4(t19, t18)
	 *
	 * NOTE: we cannot do this if the second instruction's assignee is noted as setting condition codes
	 * because a lea would destroy any use of condition codes
	 */
	if(is_instruction_binary_operation(window->instruction1) == TRUE
		&& is_instruction_binary_operation_with_const(window->instruction2) == TRUE
		&& window->instruction2->operands.oir.assignee->sets_cc == FALSE
		&& window->instruction1->op == PLUS
		&& window->instruction2->op == PLUS
		&& window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
		&& variables_equal(window->instruction2->operands.oir.operand1, window->instruction1->operands.oir.assignee) == TRUE) {

		//Extract for convenience
		instruction_t* binary_operation = window->instruction1;
		instruction_t* constant_operation = window->instruction2;

		//Grab the result type out
		generic_type_t* result_type = get_destination_type_for_binary_operation_instruction(binary_operation);

		/**
		 * If we are lea compatible, we will convert
		 * from two disparate binary operations into
		 * one lea with an offset and two registers
		 */
		if(is_type_lea_compatible(result_type) == TRUE){
			//Convert this into a LEA using the addressing operands
			constant_operation->statement_type = THREE_ADDR_CODE_LEA_STMT;
			constant_operation->operands.oir.source_address_expression = (addressing_operands_t){binary_operation->operands.oir.operand1,
																									binary_operation->operands.oir.operand2,
																									constant_operation->operands.oir.constant_operand,
																									0,
																									NULL,
																									ADDRESSING_MODE_REGISTERS_AND_OFFSET};
			/**
			 * Since this is now a lea operands 1 and 2 do not exist, we'll
			 * NULL them out to reflect this
			 */
			constant_operation->operands.oir.operand1 = NULL;
			constant_operation->operands.oir.operand2 = NULL;

			//Delete the old binary operation
			delete_statement(binary_operation);

			//Rebuilt the window around the constant operation
			reconstruct_window(window, constant_operation);

			//This is a change
			changed = TRUE;
		}
	}


	/**
	 * If we have two adjacent binary operations where one is a bin_op_with_const
	 * and one is a plain bin_op, there may be chances for us to convert them
	 * into lea statements
	 *
	 * Example:
	 * t21 <- ^t8_0 * 4
	 * t22 <- t19 + 21
	 *
	 * Can become
	 * t22 <- (t19, ^t8_0, 4)
	 *
	 * NOTE: we can only do this combination if the second instruction's assignee
	 * does not set condition codes. Lea statements do not set condition codes, which
	 * is why we can't do this in that case
	 */
	if(is_instruction_binary_operation_with_const(window->instruction1) == TRUE
		&& is_instruction_binary_operation(window->instruction2) == TRUE
		&& window->instruction2->operands.oir.assignee->sets_cc == FALSE
		&& (window->instruction1->op == STAR || window->instruction1->op == PLUS)
		&& window->instruction2->op == PLUS
		&& window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
		&& variables_equal(window->instruction2->operands.oir.operand2, window->instruction1->operands.oir.assignee) == TRUE) {

		//Extract for convenience
		instruction_t* bin_operation_with_const = window->instruction1;
		instruction_t* binary_operation = window->instruction2;

		//Grab the result type out
		generic_type_t* result_type = get_destination_type_for_binary_operation_instruction(binary_operation);

		/**
		 * If the type here is actually compatible, then we can do this
		 */
		if(is_type_lea_compatible(result_type) == TRUE){
			switch(bin_operation_with_const->op){
				/**
				 * For the case of a plus:
				 * 	t21 <- t20 + 8
				 * 	t22 <- t19 + t21
				 *
				 * 	t22 <- 8(t19, t20)
				 */
				case PLUS: {
					//Convert instruction2 into a lea
					binary_operation->statement_type = THREE_ADDR_CODE_LEA_STMT;
					binary_operation->operands.oir.source_address_expression = (addressing_operands_t){binary_operation->operands.oir.operand1,
																											bin_operation_with_const->operands.oir.operand1,
																											bin_operation_with_const->operands.oir.constant_operand,
																											0,
																											NULL,
																											ADDRESSING_MODE_REGISTERS_AND_OFFSET};
					/**
					 * Since this is now a lea operands 1 and 2 do not exist, we'll
					 * NULL them out to reflect this
					 */
					binary_operation->operands.oir.operand1 = NULL;
					binary_operation->operands.oir.operand2 = NULL;

					//Once this is done we can scrap the first instruction
					delete_statement(bin_operation_with_const);

					//Rebuild the window around the binary operation
					reconstruct_window(window, binary_operation);
					changed = TRUE;
					break;
				}

				/**
				 * For the case of a *:
				 * 	t21 <- t20 * 8
				 * 	t22 <- t19 + t21
				 *
				 * 	t22 <- (t19, t20, 8)
				 */
				case STAR: {
					//We need to make sure that we have a compatible power of 2, otherwise this will all break down
					if(is_constant_lea_compatible_power_of_2(bin_operation_with_const->operands.oir.constant_operand) == FALSE){
						break;
					}

					//Convert instruction2 into a lea
					binary_operation->statement_type = THREE_ADDR_CODE_LEA_STMT;
					binary_operation->operands.oir.source_address_expression = (addressing_operands_t){binary_operation->operands.oir.operand1,
																											bin_operation_with_const->operands.oir.operand1,
																											NULL,
																											bin_operation_with_const->operands.oir.constant_operand->constant_value.signed_long_constant,
																											NULL,
																											ADDRESSING_MODE_REGISTERS_AND_SCALE};
					/**
					 * Since this is now a lea operands 1 and 2 do not exist, we'll
					 * NULL them out to reflect this
					 */
					binary_operation->operands.oir.operand1 = NULL;
					binary_operation->operands.oir.operand2 = NULL;
					
					//Once this is done we can scrap the first instruction
					delete_statement(bin_operation_with_const);

					//Rebuild the window around the binary operation
					reconstruct_window(window, binary_operation);
					changed = TRUE;
					break;
				}

				//By default do nothing
				default:
					break;
			}
		}
	}


	/**
	 * ========================= Combining lea's with constant binary operations =======================
	 * Combine leas specifically for rip-relative addressing with binary operations. This is a very
	 * unique case and as such does not come up much, but the benefit is there for this so we will do it
	 *
	 *
	 * CASE 1:
	 * 	 t45 <- global_var(t3)
	 * 	 t46 <- t45 + 12
	 *
	 * 	 Turns into:
	 * 	 	t46 <- 12+global_var(t3)
	 *
	 * CASE 2:
	 * 	t45 <- 12+global_var(t3)
	 * 	t46 <- t45 + 16
	 *
	 * 	Turns into:
	 * 		t46 <- 18+global_var(t3)
	 *
	 * NOTE: if the second operand is noted as setting condition codes, this cannot be allowed because lea
	 * statements do not ever set condition codes
	 */
	if(window->instruction2 != NULL
		&& window->instruction1->statement_type == THREE_ADDR_CODE_LEA_STMT
		&& window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP //Make sure it's a temp var
		&& window->instruction2->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT 
		&& window->instruction2->operands.oir.assignee->sets_cc == FALSE
		&& variables_equal(window->instruction1->operands.oir.assignee, window->instruction2->operands.oir.operand1) == TRUE){

		//Grab these for convenience
		instruction_t* first_lea = window->instruction1;
		instruction_t* second_bin_op = window->instruction2;
		addressing_operands_t* lea_operands = &(first_lea->operands.oir.source_address_expression);

		switch(lea_operands->addressing_mode){
			/**
			 * 	 t45 <- global_var(t3)
			 * 	 t46 <- t45 + 12
			 *
			 * 	 Turns into:
			 * 	 	t46 <- 12+global_var(t3)
			 */
			case ADDRESSING_MODE_RIP_RELATIVE: {
				//Back-copy the assignee and op1_const
				first_lea->operands.oir.assignee = second_bin_op->operands.oir.assignee;

				//Change the address offset and addressing mode for the lea operands
				lea_operands->address_offset = second_bin_op->operands.oir.constant_operand;
				lea_operands->addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;

				//The second instruction is now useless
				delete_statement(second_bin_op);

				//And we will rebuild around the first instruction
				reconstruct_window(window, first_lea);
				changed = TRUE;
				break;
			}

			/**
			 * 	t45 <- 12+global_var(t3)
			 * 	t46 <- t45 + 16
			 *
			 * 	Turns into:
			 * 		t46 <- 18+global_var(t3)
			 */
			case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET: {
				//Back-copy the assignee
				first_lea->operands.oir.assignee = second_bin_op->operands.oir.assignee;

				//Add the 2 constants together, the result will be in the first one's constant
				add_constants(lea_operands->address_offset, second_bin_op->operands.oir.constant_operand);

				//The second instruction is now useless
				delete_statement(second_bin_op);

				//And we will rebuild around the first instruction
				reconstruct_window(window, first_lea);
				changed = TRUE;
				break;
			}

			//By default do nothing
			default:
				break;
		}
	}

	/**
	 * ====================== Combining source address operands and operations =============
	 *
	 * If we have an operation that uses a source memory address, preceeded by any
	 * kind of operation that is resulting in a temp assignment(think binary operation, lea, constant
	 * assignment, etc.), then we will look to see if we are able to combine the first operation
	 * with the addressing expression. There are instances where we are able to smash mulitple
	 * expressions into one big addressing mode expression, which is always a win for us when
	 * it comes to instruction complexity
	 */
	if(does_statement_use_source_addressing_operation(window->instruction2) == TRUE
		&& is_variable_single_use_temp_var(window->instruction1->operands.oir.assignee) == TRUE){
		//Extract these values for convenience
		instruction_t* to_be_combined = window->instruction1;
		instruction_t* addressing_operation = window->instruction2;
		addressing_operands_t* address_operands = &(addressing_operation->operands.oir.source_address_expression);

		/**
		 * There are now two paths that we have. We could have the temp
		 * assignee as being equal to the very first address operand, which
		 * will take use down one simplification path. The other option is that
		 * the second address operand is equal to the assignee, which is a different
		 * path. These paths are *mutually exclusive*. In the rare event that they
		 * do match, it will be picked up in the next go around
		 */
		if(does_addressing_mode_use_address_operand1(address_operands->addressing_mode) == TRUE
			&& variables_equal(address_operands->address_operand1, to_be_combined->operands.oir.assignee) == TRUE){
			/**
			 * Go based on what kind of statement we have as the first way to split
			 */
			switch(to_be_combined->statement_type){
				case THREE_ADDR_CODE_ASSN_STMT:
					combine_assignment_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;
					
				case THREE_ADDR_CODE_ASSN_CONST_STMT:
					combine_constant_assignment_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				case THREE_ADDR_CODE_BIN_OP_STMT:
					combine_binary_operation_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
					combine_constant_binary_operation_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				case THREE_ADDR_CODE_LEA_STMT:
					combine_lea_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				/**
				 * Anything else we don't support so we just leave
				 */
				default:
					break;
			}

		} else if(does_addressing_mode_use_address_operand2(address_operands->addressing_mode) == TRUE
			&& variables_equal(address_operands->address_operand2, to_be_combined->operands.oir.assignee) == TRUE){
			/**
			 * Go based on what kind of statement we have as the first way to split
			 */
			switch(to_be_combined->statement_type){
				case THREE_ADDR_CODE_ASSN_STMT:
					combine_assignment_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				case THREE_ADDR_CODE_ASSN_CONST_STMT:
					combine_constant_assignment_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
					combine_constant_binary_operation_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				case THREE_ADDR_CODE_LEA_STMT:
					combine_lea_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_SOURCE, &changed);
					break;

				/**
				 * Anything else we don't support so we just leave
				 */
				default:
					break;
			}
		}
	}

	/**
	 * ====================== Combining destination address operands and operations =============
	 *
	 * If we have an operation that uses a destination memory address, preceeded by any
	 * kind of operation that is resulting in a temp assignment(think binary operation, lea, constant
	 * assignment, etc.), then we will look to see if we are able to combine the first operation
	 * with the addressing expression. There are instances where we are able to smash mulitple
	 * expressions into one big addressing mode expression, which is always a win for us when
	 * it comes to instruction complexity
	 *
	 * NOTE: we specifically skip indirect jump statements here as this does not apply to them
	 */
	if(does_statement_use_destination_addressing_operation(window->instruction2) == TRUE
		&& window->instruction2->statement_type != THREE_ADDR_CODE_INDIRECT_JUMP_STMT
		&& is_variable_single_use_temp_var(window->instruction1->operands.oir.assignee) == TRUE){
		//Extract these values for convenience
		instruction_t* to_be_combined = window->instruction1;
		instruction_t* addressing_operation = window->instruction2;
		addressing_operands_t* address_operands = &(addressing_operation->operands.oir.destination_address_expression);

		/**
		 * There are now two paths that we have. We could have the temp
		 * assignee as being equal to the very first address operand, which
		 * will take use down one simplification path. The other option is that
		 * the second address operand is equal to the assignee, which is a different
		 * path. These paths are *mutually exclusive*. In the rare event that they
		 * do match, it will be picked up in the next go around
		 */
		if(does_addressing_mode_use_address_operand1(address_operands->addressing_mode) == TRUE
			&& variables_equal(address_operands->address_operand1, to_be_combined->operands.oir.assignee) == TRUE){
			/**
			 * Go based on what kind of statement we have as the first way to split
			 */
			switch(to_be_combined->statement_type){
				case THREE_ADDR_CODE_ASSN_STMT:
					combine_assignment_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;
					
				case THREE_ADDR_CODE_ASSN_CONST_STMT:
					combine_constant_assignment_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				case THREE_ADDR_CODE_BIN_OP_STMT:
					combine_binary_operation_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
					combine_constant_binary_operation_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				case THREE_ADDR_CODE_LEA_STMT:
					combine_lea_with_address_operand1(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				/**
				 * Anything else we don't support so we just leave
				 */
				default:
					break;
			}

		} else if(does_addressing_mode_use_address_operand2(address_operands->addressing_mode) == TRUE
			&& variables_equal(address_operands->address_operand2, to_be_combined->operands.oir.assignee) == TRUE){
			/**
			 * Go based on what kind of statement we have as the first way to split
			 */
			switch(to_be_combined->statement_type){
				case THREE_ADDR_CODE_ASSN_STMT:
					combine_assignment_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				case THREE_ADDR_CODE_ASSN_CONST_STMT:
					combine_constant_assignment_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
					combine_constant_binary_operation_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				case THREE_ADDR_CODE_LEA_STMT:
					combine_lea_with_address_operand2(window, ADDRESSING_OPERANDS_SIDE_DEST, &changed);
					break;

				/**
				 * Anything else we don't support so we just leave
				 */
				default:
					break;
			}
		}
	}

	/**
	 * ====================== Simplifying source addressing expressions internally =======================
	 * We may end up with cases where addressing have multipliers that are 1, or 
	 * where their offsets end up become 0. If this is the case, we'll want to remediate those
	 * here. We do this directly after the addressing mode simplifier to catch those
	 * cases quickly. This is the specific region where we do this for the source
	 * addressing expressions
	 */
	if(does_statement_use_source_addressing_operation(window->instruction1) == TRUE) {
		instruction_t* addressing_statement = window->instruction1;
		addressing_operands_t* address_operands = &(addressing_statement->operands.oir.source_address_expression);

		/**
		 * First case: if the address multiplier is somehow 1, then it is useless
		 * and we can fold this into a different and simpler addressing expression
		 */
		if(address_operands->address_multiplier == 1){
			//First off 0 this out so we don't hit it again
			address_operands->address_multiplier = 0;

			switch(address_operands->addressing_mode){
				/**
				 * NOTE: this only works for leas
				 *
				 * We have something like: 
				 * 	t3 <- lea (, x, 1)
				 *
				 * We just convert it into t3 <- x
				 *
				 * We should already be set here with the assignee and all
				 */
				case ADDRESSING_MODE_INDEX_AND_SCALE: {
					//Only works for leas
					if(addressing_statement->statement_type != THREE_ADDR_CODE_LEA_STMT){
						break;
					}

					//Convert thsi to an assignment statement
					addressing_statement->statement_type = THREE_ADDR_CODE_ASSN_STMT;
					addressing_statement->operands.oir.operand1 = address_operands->address_operand2;

					//Completely wipe these out
					*address_operands = INITIALIZE_NULL_ADDRESS_OPERANDS;

					changed = TRUE;
					break;
				}

				/**
				 * NOTE: this only works for leas
				 *
				 * We have something like
				 * 	t3 <- lea 4(, x, 1)
				 *
				 * 	We can convert it into t3 <- x + 4
				 */
				case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE: {
					//Only works for leas
					if(addressing_statement->statement_type != THREE_ADDR_CODE_LEA_STMT){
						break;
					}

					//Convert this to a BIN OP WITH CONST
					addressing_statement->statement_type = THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT;
					addressing_statement->op = PLUS;
					addressing_statement->operands.oir.operand1 = address_operands->address_operand2;
					addressing_statement->operands.oir.constant_operand = address_operands->address_offset;

					//Completely wipe these out
					*address_operands = INITIALIZE_NULL_ADDRESS_OPERANDS;

					changed = TRUE;
					break;
				}

				/**
				 * We have something like
				 * 	t3 <- lea (x, y, 1)
				 *
				 * 	Just turn it into 
				 * 	t3 <- lea (x, y)
				 */
				case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_ONLY;
					changed = TRUE;
					break;
				}

				/**
				 * We have something like
				 * 	t3 <- lea 4(x, y, 1)
				 *
				 * 	Just turn it into 
				 * 	t3 <- lea 4(x, y)
				 */
				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;
					changed = TRUE;
					break;
				}

				/**
				 * This should be impossible to reach, the default just makes the compiler happy
				 */
				default:
					trigger_ice_panic("Unreachable addressing mode hit in mulitplier simplifier");
			}
		}

		/**
		 * Second case: if the address offset is somehow 0, then we can simplify this addressing
		 * mode to no longer use an offset constant at all
		 */
		if(does_addressing_mode_use_offset_constant(address_operands->addressing_mode)
			&& is_constant_value_zero(address_operands->address_offset) == TRUE){
			//NULL it out
			address_operands->address_offset = NULL;

			/**
			 * Run through all of the addressing modes and convert
			 * them appropriately
			 */
			switch(address_operands->addressing_mode){
				case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
					address_operands->addressing_mode = ADDRESSING_MODE_INDEX_AND_SCALE;
					break;

				case ADDRESSING_MODE_OFFSET_ONLY:
					address_operands->addressing_mode = ADDRESSING_MODE_BASE_ADDRESS_ONLY;
					break;

				case ADDRESSING_MODE_REGISTERS_AND_OFFSET:
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_ONLY;
					break;

				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_SCALE;
					break;

				case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:
					address_operands->addressing_mode = ADDRESSING_MODE_RIP_RELATIVE;
					break;

				/**
				 * Should be impossible but just in case
				 */
				default:
					trigger_ice_panic("Unreachable addressing mode hit in 0 simplifier");
			}
		}
	}

	/**
	 * ====================== Simplifying destination addressing expressions internally =======================
	 * We may end up with cases where addressing have multipliers that are 1, or 
	 * where their offsets end up become 0. If this is the case, we'll want to remediate those
	 * here. We do this directly after the addressing mode simplifier to catch those
	 * cases quickly. This is the specific region where we do this for the source
	 * addressing expressions
	 */
	if(does_statement_use_destination_addressing_operation(window->instruction1) == TRUE) {
		instruction_t* addressing_statement = window->instruction1;
		addressing_operands_t* address_operands = &(addressing_statement->operands.oir.destination_address_expression);

		/**
		 * First case: if the address multiplier is somehow 1, then it is useless
		 * and we can fold this into a different and simpler addressing expression
		 */
		if(address_operands->address_multiplier == 1){
			//First off 0 this out so we don't hit it again
			address_operands->address_multiplier = 0;

			switch(address_operands->addressing_mode){
				/**
				 * We have something like
				 * 	t3 <- lea (x, y, 1)
				 *
				 * 	Just turn it into 
				 * 	t3 <- lea (x, y)
				 */
				case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_ONLY;
					changed = TRUE;
					break;
				}

				/**
				 * We have something like
				 * 	t3 <- lea 4(x, y, 1)
				 *
				 * 	Just turn it into 
				 * 	t3 <- lea 4(x, y)
				 */
				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;
					changed = TRUE;
					break;
				}

				/**
				 * This should be impossible to reach, the default just makes the compiler happy
				 */
				default:
					trigger_ice_panic("Unreachable addressing mode hit in mulitplier simplifier");
			}
		}

		/**
		 * Second case: if the address offset is somehow 0, then we can simplify this addressing
		 * mode to no longer use an offset constant at all
		 */
		if(does_addressing_mode_use_offset_constant(address_operands->addressing_mode)
			&& is_constant_value_zero(address_operands->address_offset) == TRUE){
			//NULL it out
			address_operands->address_offset = NULL;

			/**
			 * Run through all of the addressing modes and convert
			 * them appropriately
			 */
			switch(address_operands->addressing_mode){
				case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
					address_operands->addressing_mode = ADDRESSING_MODE_INDEX_AND_SCALE;
					break;

				case ADDRESSING_MODE_OFFSET_ONLY:
					address_operands->addressing_mode = ADDRESSING_MODE_BASE_ADDRESS_ONLY;
					break;

				case ADDRESSING_MODE_REGISTERS_AND_OFFSET:
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_ONLY;
					break;

				case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
					address_operands->addressing_mode = ADDRESSING_MODE_REGISTERS_AND_SCALE;
					break;

				case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:
					address_operands->addressing_mode = ADDRESSING_MODE_RIP_RELATIVE;
					break;

				/**
				 * Should be impossible but just in case
				 */
				default:
					trigger_ice_panic("Unreachable addressing mode hit in 0 simplifier");
			}
		}
	}

	/**
	 * ==================== On-the-fly logical and/or ========================
	 * t27 <- 5
	 * t27 <- t27 && 68
	 *
	 * t27 <- 1
	 *
	 * Or
	 * t27 <- 5
	 * t27 <- t27 || 68
	 *
	 * t27 <- 1
	 */
	if(window->instruction1->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT 
		&& window->instruction2 != NULL
		&& window->instruction2->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT
		&& (window->instruction2->op == DOUBLE_AND || window->instruction2->op == DOUBLE_OR)
		&& variables_equal(window->instruction2->operands.oir.operand1, window->instruction1->operands.oir.assignee) == TRUE){

		//Grab these two out for convenience
		instruction_t* constant_assignment = window->instruction1;
		instruction_t* binary_operation = window->instruction2;

		//We will handle the constants accordingly
		if(binary_operation->op == DOUBLE_OR) {
			logical_or_constants(binary_operation->operands.oir.constant_operand, constant_assignment->operands.oir.constant_operand);
		} else {
			logical_and_constants(binary_operation->operands.oir.constant_operand, constant_assignment->operands.oir.constant_operand);
		}

		//Instruction 2 is now simply an assign const statement
		binary_operation->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

		//Wipe out operand1
		binary_operation->operands.oir.operand1 = NULL;

		/**
		 * Instruction 1 is now completely useless *if* that was the only time that
		 * his assignee was used. Otherwise, we need to keep it in
		 */
		if(get_use_count_for_variable(constant_assignment->operands.oir.assignee) <= 0){
			delete_statement(constant_assignment);
		}

		//Reconstruct the window with instruction 2 as the start
		reconstruct_window(window, binary_operation);

		//This counts as a change
		changed = TRUE;
	}


	/**
	 * Simplifying binary operations with logical and/or
	 */
	if(window->instruction1->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT){
		//For convenience extract this
		instruction_t* current_instruction = window->instruction1;

		switch(current_instruction->op){
			/**
			 * ======================= Logical And operation simplifying ==========================
			 * t2 <- t4 && 0 === set t2 to be 0
			 * t2 <- t4 && (non-zero) === test t4,t4 and setne t2 if t4 isn't 0
			 *
			 * It is safe to assume that a logical and binary operation with constant is always
			 * simplifiable
			 */
			case DOUBLE_AND: {
				//First option - the value is 0
				if(is_constant_value_zero(current_instruction->operands.oir.constant_operand) == TRUE){
					//It's now just an assign statement
					current_instruction->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

					//Wipe out op1
					current_instruction->operands.oir.operand1 = NULL;

				//Otherwise, the value is not 0
				} else {
					three_addr_const_t* constant_operand = current_instruction->operands.oir.constant_operand;
					three_addr_var_t* operand1 = current_instruction->operands.oir.operand1;

					//Extract the type that we're testing on
					generic_type_t* testing_on_type = get_operand_type_for_logical_operation(cfg_reference->type_symtab, operand1->type, constant_operand->type);

					//First we add a test instruction
					instruction_t* test_instruction = test_instruction = emit_test_if_not_zero_statement(emit_temp_var(u8), operand1, testing_on_type, current_instruction->line_number);
								
					//The result of this will be used for our set instruction
					instruction_t* setne_instruction = emit_setne_code(emit_temp_var(u8), test_instruction->operands.oir.assignee);

					//Assign the two over
					instruction_t* assignment = emit_assignment_instruction(current_instruction->operands.oir.assignee, setne_instruction->operands.oir.assignee, current_instruction->line_number);

					//Insert these both in beforehand
					insert_instruction_before_given(test_instruction, current_instruction);
					insert_instruction_before_given(setne_instruction, current_instruction);
					insert_instruction_before_given(assignment, current_instruction);

					//And then remove this now useless current instruction
					delete_statement(current_instruction);

					//Reconstruct the window based on the set instruction
					reconstruct_window(window, assignment);
				}

				//We changed something
				changed = TRUE;
				break;
			}

			/**
			 * ======================= Logical OR operation simplifying ==========================
			 * t2 <- t4 || 0 === test t4, t4 and setne t2 if t4 isn't 0
			 * t2 <- t4 || (non-zero) === t2 <- 1
			 *
			 * It is safe to assume that a logical and binary operation with constant is always
			 * simplifiable
			 */
			case DOUBLE_OR: {
				three_addr_const_t* constant_operand = current_instruction->operands.oir.constant_operand;
				three_addr_var_t* operand1 = current_instruction->operands.oir.operand1;

				//First option - the value is 0. If it is, then anything else is irrelevant
				if(is_constant_value_zero(constant_operand) == TRUE){
					//Extract the type that we're testing on
					generic_type_t* testing_on_type = get_operand_type_for_logical_operation(cfg_reference->type_symtab, operand1->type, constant_operand->type);

					//First we add a test instruction
					instruction_t* test_instruction = test_instruction = emit_test_if_not_zero_statement(emit_temp_var(u8), operand1, testing_on_type, current_instruction->line_number);
								
					//The result of this will be used for our set instruction
					instruction_t* setne_instruction = emit_setne_code(emit_temp_var(u8), test_instruction->operands.oir.assignee);

					//Assign the two over
					instruction_t* assignment = emit_assignment_instruction(current_instruction->operands.oir.assignee, setne_instruction->operands.oir.assignee, current_instruction->line_number);

					//Insert these both in beforehand
					insert_instruction_before_given(test_instruction, current_instruction);
					insert_instruction_before_given(setne_instruction, current_instruction);
					insert_instruction_before_given(assignment, current_instruction);

					//And then remove this now useless current instruction
					delete_statement(current_instruction);

					//Reconstruct the window based on the set instruction
					reconstruct_window(window, assignment);

				//Otherwise, the value is not 0
				} else {
					//It's now just an assign statement
					current_instruction->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

					//Wipe out op1
					current_instruction->operands.oir.operand1 = NULL;

					//Set the constant's value to 1
					current_instruction->operands.oir.constant_operand->constant_value.signed_long_constant = 1;
				}

				//We changed something
				changed = TRUE;
				break;
			}

			//By default do nothing
			default:
				break;
		}
	}

	/**
	 * ================== Arithmetic Operation Simplifying ==========================
	 * After we do all of this folding, we can stand to ask the question of if we 
	 * have any simple arithmetic operations that can be folded together. Our first
	 * example of this is arithmetic operations with 0
	 *
	 * There are many cases here which allow simplification. Here are the first
	 * few with zero:
	 *
	 * t2 <- t4 + 0 can just become t2 <- t4
	 * t2 <- t4 - 0 can just become t2 <- t4
	 * t2 <- t4 * 0 can just become t2 <- 0 
	 * t2 <- t4 / 0 will stay the same, but we will produce an error
	 * 
	 * Logical operators(somewhat different)
	 * t2 <- t4 || 0 === test t4,t4 and setne t2(if t4 isn't 0)
	 * t2 <- t4 || (non-zero) === set t2 to be 1
	 * 
	 *
	 * These may seem trivial, but this is not so uncommon when we're doing address calculation
	 */
	//The current instruction pointer
	instruction_t* first_instruction = window->instruction1;

	/**
	 * We have a chance to do some optimizations if we see a BIN_OP_WITH_CONST. It will
	 * have been primed for us by the constant folding portion. Now, we'll search and see
	 * if we're able to simplify some instructions
	 */
	if(first_instruction->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT){
		//Grab this out for convenience
		three_addr_const_t* constant = first_instruction->operands.oir.constant_operand;

		//If this is 0, then we can optimize
		if(is_constant_value_zero(constant) == TRUE){
			//Switch based on current instruction's op
			switch(first_instruction->op){
				//If we made it out of this conditional with the flag being set, we can simplify.
				//If this is the case, then this just becomes a regular assignment expression
				case PLUS:
				case MINUS:
				case L_SHIFT:
				case R_SHIFT: {
					//We're just assigning here
					first_instruction->statement_type = THREE_ADDR_CODE_ASSN_STMT;
					//Wipe the values out
					first_instruction->operands.oir.constant_operand = NULL;

					//Also scrap the op
					first_instruction->op = BLANK;

					//We changed something
					changed = TRUE;
					break;
				}

				case STAR: {
					//Now we're assigning a const
					first_instruction->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

					//The constant is still the same thing(0), let's just wipe out the ops
					first_instruction->operands.oir.operand1 = NULL;

					//We changed something
					changed = TRUE;
					break;
				}

				//Just do nothing here
				default:
					break;
			}

		/**
		 * Notice how we do NOT mark any change as true here. This is because, even though yes we
		 * did change the instructions, the sliding window itself did not change at all. This is
		 * an important note as if we did mark a change, there are cases where this could
		 * cause an infinite loop
		 *
		 * What if this is a 1? Well if it is, we can transform this statement into an inc or dec statement
		 * if it's addition or subtraction, or we can turn it into a simple assignment statement if it's multiplication
		 * or division
		 */
		} else if(is_constant_value_one(constant) == TRUE){
			//Switch based on the op in the current instruction
			switch(first_instruction->op){
				/**
				* If it's an addition statement, turn it into an inc statement
				*
				* NOTE: for addition and subtraction, since we'll be turning this into inc/dec statements, we'll
				* want to first make sure that the assignees are not temporary variables. If they are temporary variables,
				* then doing this would mess the whole operation up
				*/
				case PLUS:
					/**
					 * If we don't have something like x_1 = x_0 + 1, we can't be doing this so we'll leave
					 */
					if(variables_equal_no_ssa(first_instruction->operands.oir.assignee, first_instruction->operands.oir.operand1) == FALSE){
						break;
					}

					//Now turn it into an inc statement
					first_instruction->statement_type = THREE_ADDR_CODE_INC_STMT;
					//Wipe the values out
					first_instruction->operands.oir.constant_operand = NULL;
					first_instruction->op = BLANK;

					//We changed something
					changed = TRUE;
					break;

				case MINUS:
					/**
					 * If we don't have something like x_1 = x_0 - 1, we can't be doing this so we'll leave
					 */
					if(variables_equal_no_ssa(first_instruction->operands.oir.assignee, first_instruction->operands.oir.operand1) == FALSE){
						break;
					}

					//Change what the class is
					first_instruction->statement_type = THREE_ADDR_CODE_DEC_STMT;
					//Wipe the values out
					first_instruction->operands.oir.constant_operand = NULL;
					first_instruction->op = BLANK;

					//We changed something
					changed = TRUE;
					break;

				//These are both the same - handle a 1 multiply, 1 divide
				case STAR:
				case F_SLASH:
					//Change it to a regular assignment statement
					first_instruction->statement_type = THREE_ADDR_CODE_ASSN_STMT;
					//Wipe the operator out
					first_instruction->operands.oir.constant_operand = NULL;
					first_instruction->op = BLANK;

					//We changed something
					changed = TRUE;
					break;

				//Modulo by 1 will always result in 0
				case MOD:
					//Change it to a regular assignment statement
					first_instruction->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;

					//This is blank
					first_instruction->op = BLANK;

					//We no longer even need our op1
					first_instruction->operands.oir.operand1 = NULL;

					//We can modify op1 const to just be 0 now. This is lazy but it
					//works, we'll just 0 out all 64 bits
					first_instruction->operands.oir.constant_operand->constant_value.signed_long_constant = 0;

					//We changed something
					changed = TRUE;
					break;

				//Just bail out
				default:
					break;
			}

		/**
		 * What if we have a power of 2 here? For any kind of multiplication or division, this can
		 * be optimized into a left or right shift if we have a compatible type(not a float) *and*
		 * the assignee is equal to the variable being multiplied
		 */
		} else if(is_constant_power_of_2(constant) == TRUE){
			/**
			 * Multiplication and/or division are the only things that could benefit from this
			 */
			switch(first_instruction->op){
				/**
				 * Due to the way that we now handle shift instructions, we should just be
				 * able to turn this into a shift and left the actual instruction converter
				 * handle it afterwards. All we'll need to do is update the constant and the
				 * instruction type
				 */
				case STAR:
					first_instruction->op = L_SHIFT;
					update_constant_with_log2_value(first_instruction->operands.oir.constant_operand);

					changed = TRUE;
					break;

				/**
				 * Due to the way that we now handle shift instructions, we should just be
				 * able to turn this into a shift and left the actual instruction converter
				 * handle it afterwards. All we'll need to do is update the constant and the
				 * instruction type
				 */
				case F_SLASH:
					first_instruction->op = R_SHIFT;
					update_constant_with_log2_value(first_instruction->operands.oir.constant_operand);

					changed = TRUE;
					break;

				/**
				 * This is going to be valid no matter what. We will let the helper handle
				 * it. The helper will account for the different scenarios that we may have
				 */
				case MOD:
					optimize_mod_by_power_of_2(window);

					changed = TRUE;
					break;

				//Do nothing
				default:
					break;
			}
		}
	}

	/**
	 * ================== Combining loads with source arguments for binary operations =========================
	 * In x86, many binary operations support having a source operand that is from memory. Doing this condenses
	 * what would normally be a load and then an op into just one operation, which reduces overall register
	 * pressure and looks cleaner. Due to the way this usually works in OIR we're only going to have to check
	 * this for instructions 1 and 2(1 being the load source, 2 being the load destination)
	 */
	if(is_instruction_non_converting_load_operation(window->instruction1) == TRUE
		&& window->instruction1->operands.oir.assignee->variable_type == VARIABLE_TYPE_TEMP
		&& get_use_count_for_variable(window->instruction1->operands.oir.assignee) <= 1
		&& is_instruction_memory_operand_compatible_binary_operation(window->instruction2) == TRUE
		&& variables_equal(window->instruction2->operands.oir.operand2, window->instruction1->operands.oir.assignee) == TRUE){

		//Let the helper take care of the whole thing
		combine_binary_operation_with_source_operand_load(window);
		changed = TRUE;
	}

	/**
	 * ================================ Memory copy statement remediation ====================================
	 * Now that this window has had the opportunity to be simplified, we can go through and convert any memory
	 * copy statements into equivalent load and store statements. We do this now as opposed to later to give a chance
	 * for the addressing mode operation inside of the memory copy to be fully simplified before we 
	 * 
	 */

	//Return whether or not we changed the block return changed;
	return changed;
}


/**
 * Make one pass through the sliding window for simplification. This could include folding,
 * etc. Simplification happens first over the entirety of the OIR using the sliding window
 * technique. Following this, the instruction selector runs over the same area
 */
static u_int8_t simplifier_pass(basic_block_t* entry){
	//First we'll grab the entry
	basic_block_t* current = entry;

	u_int8_t window_changed = FALSE;
	u_int8_t changed;

	//So long as this isn't NULL
	while(current != NULL){
		changed = FALSE;
		
		//Initialize the sliding window(very basic, more to come)
		instruction_window_t window = initialize_instruction_window(current);

		//Run through and simplify everything we can
		do{
			//Simplify the window
			changed = simplify_window(&window);

			//Set this flag if it was changed
			window_changed |= changed;

			//And slide it
			slide_window(&window);

		//So long as we aren't at the end
		} while(window.instruction1 != NULL);

		//Advance to the direct successor
		current = current->direct_successor;
	}

	//Give back whether or not it's been changed
	return window_changed;
}


/**
 * Get the value name for a given variable and *concatenate* it into
 * a given dynamic string. It is a assumed that the string has been
 * allocated by the caller
 *
 * All variables in Ollie have a unique variable ID. It is for this reason that we are
 * able to use the variable ID for both temporary and non-temporary variables
 */
static void concatenate_value_name_string(three_addr_var_t* variable, dynamic_string_t* output){
	//Allocate a temporary buffer for this
	static char buffer[1000];

	switch(variable->variable_type){
		/**
		 * Temporary variables just output as t_<variable_id>
		 */
		case VARIABLE_TYPE_TEMP:
			sprintf(buffer, "t_%d", variable->variable_id);
			break;

		/**
		 * For non temps that have SSA generations we will
		 * do V_<variable_id>_<ssa_generation>
		 */
		case VARIABLE_TYPE_NON_TEMP:
			sprintf(buffer, "V_%d_%d", variable->variable_id, variable->ssa_generation);
			break;

		/**
		 * For memory address variables we will do M_<variable_id>_<ssa_generation>
		 */
		case VARIABLE_TYPE_MEMORY_ADDRESS:
			sprintf(buffer, "M_%d_%d", variable->variable_id, variable->ssa_generation);
			break;

		/**
		 * For stack memory address variables we will do M_<variable_id>_<ssa_generation>
		 */
		case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS:
			sprintf(buffer, "SM_%d_%d", variable->variable_id, variable->ssa_generation);
			break;

		/**
		 * Local constants are already unique so we can just print them
		 * out as is
		 */
		case VARIABLE_TYPE_LOCAL_CONSTANT:
			sprintf(buffer, ".LC%d", variable->associated_memory_region.local_constant->local_constant_id);
			break;

		/**
		 * Function addresses just output the name of the underlying function
		 */
		case VARIABLE_TYPE_FUNCTION_ADDRESS:
			sprintf(buffer, "%s", variable->associated_memory_region.rip_relative_function->func_name.string);
			break;

		default:
			fprintf(stderr, "Fatal internal compiler error: unrecognized variable type detected in value name generator\n");
			exit(1);
	}

	//Finally concatenate this to the output
	dynamic_string_concatenate(output, buffer);
}


/**
 * Get the value name for a given constant and concatenate it to the given output
 *
 * These will all look like: <constant_type>_<constant_value>
 */
static void concatenate_constant_value_name_string(three_addr_const_t* constant, dynamic_string_t* output){
	//For holding constant strings - reused a bunch
	static char constant_buffer[1000];

	/**
	 * We only support numeric and char constants for this. Everything
	 * else goes to error as we should not be seeing it
	 */
	switch(constant->const_type){
		case BYTE_CONST:
			sprintf(constant_buffer, "%d_%d", BYTE_CONST, constant->constant_value.signed_byte_constant);
			break;
		case BYTE_CONST_FORCE_U:
			sprintf(constant_buffer, "%d_%d", BYTE_CONST_FORCE_U, constant->constant_value.unsigned_byte_constant);
			break;
		case CHAR_CONST:
			sprintf(constant_buffer, "%d_%d", CHAR_CONST, constant->constant_value.char_constant);
			break;
		case SHORT_CONST:
			sprintf(constant_buffer, "%d_%d", SHORT_CONST, constant->constant_value.signed_short_constant);
			break;
		case SHORT_CONST_FORCE_U:
			sprintf(constant_buffer, "%d_%d", SHORT_CONST_FORCE_U, constant->constant_value.unsigned_short_constant);
			break;
		case INT_CONST:
			sprintf(constant_buffer, "%d_%d", INT_CONST, constant->constant_value.signed_integer_constant);
			break;
		case INT_CONST_FORCE_U:
			sprintf(constant_buffer, "%d_%d", INT_CONST_FORCE_U, constant->constant_value.unsigned_integer_constant);
			break;
		case LONG_CONST:
			sprintf(constant_buffer, "%d_%ld", LONG_CONST, constant->constant_value.signed_long_constant);
			break;
		case LONG_CONST_FORCE_U:
			sprintf(constant_buffer, "%d_%ld", LONG_CONST_FORCE_U, constant->constant_value.unsigned_long_constant);
			break;
		case STACK_PASSED_PARAM_OFFSET:
			sprintf(constant_buffer, "%d_%ld", STACK_PASSED_PARAM_OFFSET, constant->constant_value.unsigned_long_constant);
			break;
		default:
			fprintf(stderr, "Fatal internal compiler error: unsupported constant type %d given to value numberer\n", constant->const_type);
			exit(1);
	}

	//Concatenate this to the output
	dynamic_string_concatenate(output, constant_buffer);
}


/**
 * Concatenate an integer to the back of a value name string. This is used for lea indexes
 */
static void concatenate_integer_to_value_name_string(int64_t integer, dynamic_string_t* output){
	//For holding constant strings - reused a bunch
	static char constant_buffer[50];

	//Print this into the buffer and concatenate to the output
	sprintf(constant_buffer, "%ld", integer);
	dynamic_string_concatenate(output, constant_buffer);
}


/**
 * Special helper that will generate the GVN key for an addressing operand set. This is standard
 * across all expressions that use addressing operands
 */
static inline void generate_gvn_key_for_addressing_operands(addressing_operands_t* operands, dynamic_string_t* textual_key){
	dynamic_string_add_char_to_back(textual_key, operands->addressing_mode);

	//Based on the addressing mode these all get different names
	switch(operands->addressing_mode){
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY:{
			concatenate_value_name_string(operands->address_operand1, textual_key);
			break;
		}

		case ADDRESSING_MODE_INDEX_AND_SCALE:{
			concatenate_value_name_string(operands->address_operand2, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_integer_to_value_name_string(operands->address_multiplier, textual_key);
			break;
		}

		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:{
			concatenate_constant_value_name_string(operands->address_offset, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand2, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_integer_to_value_name_string(operands->address_multiplier, textual_key);
			break;
		}

		case ADDRESSING_MODE_OFFSET_ONLY:{
			concatenate_constant_value_name_string(operands->address_offset, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand1, textual_key);
			break;
		}

		case ADDRESSING_MODE_REGISTERS_AND_SCALE:{
			concatenate_value_name_string(operands->address_operand1, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand2, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_integer_to_value_name_string(operands->address_multiplier, textual_key);
			break;
		}

		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:{
			concatenate_constant_value_name_string(operands->address_offset, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand1, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand2, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_integer_to_value_name_string(operands->address_multiplier, textual_key);
			break;
		}

		case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:{
			concatenate_constant_value_name_string(operands->address_offset, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand1, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->rip_offset_var, textual_key);
			break;
		}

		case ADDRESSING_MODE_RIP_RELATIVE:{
			concatenate_value_name_string(operands->address_operand1, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->rip_offset_var, textual_key);
			break;
		}

		case ADDRESSING_MODE_REGISTERS_ONLY:{
			concatenate_value_name_string(operands->address_operand1, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand2, textual_key);
			break;
		}

		case ADDRESSING_MODE_REGISTERS_AND_OFFSET:{
			concatenate_constant_value_name_string(operands->address_offset, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand1, textual_key);
			dynamic_string_add_char_to_back(textual_key, '_');
			concatenate_value_name_string(operands->address_operand2, textual_key);
			break;
		}

		/**
		 * Some invalid addressing mode here. Examples include "addressing mode none"
		 */
		default:{
			fprintf(stderr, "Fatal internal compiler error: Invalid addressing mode %s in lea value numberer", addressing_mode_to_string(operands->addressing_mode));
			exit(1);
		}
	}
}


/**
 * Generate the key for a given instruction. The key for a given
 * instruction consists of the instruction type converted to a char *and*
 * the variables that are inside of it. We are given an allocated
 * dynamic string as the key for this function and we will populate it
 *
 * Remember that these value names are not meant to be anything fancy, they
 * just need to be unique. As such we will generate the value names with
 * some distinguishable starting keys and their given operand values
 */
static inline void generate_gvn_key_for_instruction(instruction_t* instruction, dynamic_string_t* textual_key){
	//Based on the instruction type we generate different keys
	switch(instruction->statement_type){
		case THREE_ADDR_CODE_PHI_STMT: {
			dynamic_string_concatenate(textual_key, "PHI");

			//Concatenate the variable name of each of the parameters onto the end
			for(int32_t i = 0; i < instruction->parameters.phi_parameters.current_index; i++){
				//Get the value out
				phi_parameter_t* parameter = get_phi_parameter_at_index(&(instruction->parameters.phi_parameters), i);

				//Grab it's value name
				concatenate_value_name_string(parameter->variable, textual_key);
			}

			break;
		}

		/**
		 * For a bin op statement we'll have
		 * value names like BINx_0+y_0
		 *
		 * NOTE: some binary operation statements can have addressing
		 * modes in them. We will generate the GVN addressing mode key
		 * instead of the second operand if this is the case
		 */
		case THREE_ADDR_CODE_BIN_OP_STMT: {
			//Starting key
			dynamic_string_concatenate(textual_key, "BIN");
			
			//First op
			concatenate_value_name_string(instruction->operands.oir.operand1, textual_key);

			//Actual opcode
			dynamic_string_add_char_to_back(textual_key, instruction->op);

			//Based on whether or not we have memory access do this
			if(instruction->memory_access_type == NO_MEMORY_ACCESS){
				//Second op
				concatenate_value_name_string(instruction->operands.oir.operand2, textual_key);
			} else {
				//Let the helper create the addressing expression key
				generate_gvn_key_for_addressing_operands(&(instruction->operands.oir.source_address_expression), textual_key);
			}

			break;
		}

		/**
		 * For lea statements, we'll have names based on the addressing mode that
		 * we're using for the lea statement
		 */
		case THREE_ADDR_CODE_LEA_STMT: {
			//Starting key that also include the addressing mode
			dynamic_string_concatenate(textual_key, "LEA");

			//Let the helper create the addressing expression key
			generate_gvn_key_for_addressing_operands(&(instruction->operands.oir.source_address_expression), textual_key);
			break;
		}
			
		/**
		 * For bin op with const statements we'll
		 * have value names like BINx_0-2
		 */
		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT: {
			//Starting key
			dynamic_string_concatenate(textual_key, "BIN");
			
			//First op
			concatenate_value_name_string(instruction->operands.oir.operand1, textual_key);

			//Actual opcode
			dynamic_string_add_char_to_back(textual_key, instruction->op);

			//Constant
			concatenate_constant_value_name_string(instruction->operands.oir.constant_operand, textual_key);
			break;
		}
 
		default: {
			break;
		}
	}
}


/**
 * Get the GVN equivalent table if one exists
 *
 * We will be using the value numbering table to search.
 */
static three_addr_var_t* get_gvn_equivalent_variable(value_numbering_table_t* table, three_addr_var_t* variable){
	//Simple catch case if we hit it
	if(variable == NULL){
		return NULL;
	}

	//Clear out the search string
	clear_dynamic_string(&value_name_searcher_string);
	//Add the name to the string
	concatenate_value_name_string(variable, &value_name_searcher_string);

	//Try to find it
	three_addr_var_t* value_name_substitution = lookup_value_number_expression(table, &value_name_searcher_string);

	//Most common - it's null, just return ourselves
	if(value_name_substitution == NULL){
		return variable;

	//Otherwise we found something, so we'll hand that back
	} else {
		return value_name_substitution;
	}
}


/**
 * Replace the "current" variable with the "given" variable *and* update
 * the use count accordingly. These will all be right hand side variables
 * so we this will all be a use count, and not an assignment count
 *
 * This function returns TRUE if we could replace the variable, and FALSE if we 
 * did not
 */
static inline u_int8_t replace_rhs_variable(three_addr_var_t** current, three_addr_var_t* given){
	//If these aren't equal we replace
	if(*current != given){
		//Make this equal the given
		*current = given;

		//We did substitute
		return TRUE;

	//Otherwise we didn't
	} else {
		return FALSE;
	}
}


/**
 * For every RHS variable, we will perform variable substitutions. This is very
 * similar to the way that register allocation coalescence works except that this
 * one does not rely on interference, and instead relies on proven to be equivalent
 * variables
 *
 * This function will flag if a substution actually went through or not. This is important
 * because that is our check for whether or not this whole thing needs a simplification
 * run or not
 */
static inline u_int8_t perform_gvn_variable_substitutions(value_numbering_table_t* table, instruction_t* instruction){
	//By default assume we did not have a substitution happen
	u_int8_t substitution_occured = FALSE;
	three_addr_var_t* gvn_equivalent;

	/**
	 * For each variable try to replace them with the gvn equivalent. By bitwise ORing with
	 * the flag we will get true if we did at least one replacement
	 */
	gvn_equivalent = get_gvn_equivalent_variable(table, instruction->operands.oir.operand1);
	substitution_occured |= replace_rhs_variable(&(instruction->operands.oir.operand1), gvn_equivalent);

	gvn_equivalent = get_gvn_equivalent_variable(table, instruction->operands.oir.operand2);
	substitution_occured |= replace_rhs_variable(&(instruction->operands.oir.operand2), gvn_equivalent);

	gvn_equivalent = get_gvn_equivalent_variable(table, instruction->operands.oir.source_address_expression.address_operand1);
	substitution_occured |= replace_rhs_variable(&(instruction->operands.oir.source_address_expression.address_operand1), gvn_equivalent);

	gvn_equivalent = get_gvn_equivalent_variable(table, instruction->operands.oir.source_address_expression.address_operand2);
	substitution_occured |= replace_rhs_variable(&(instruction->operands.oir.source_address_expression.address_operand2), gvn_equivalent);

	gvn_equivalent = get_gvn_equivalent_variable(table, instruction->operands.oir.destination_address_expression.address_operand1);
	substitution_occured |= replace_rhs_variable(&(instruction->operands.oir.destination_address_expression.address_operand1), gvn_equivalent);

	gvn_equivalent = get_gvn_equivalent_variable(table, instruction->operands.oir.destination_address_expression.address_operand2);
	substitution_occured |= replace_rhs_variable(&(instruction->operands.oir.destination_address_expression.address_operand2), gvn_equivalent);

	/**
	 * Some statements have special parameter areas that need to be accounted for
	 */
	switch(instruction->statement_type){
		/**
		 * System calls and function calls have parameters that we need to account for. Note
		 * that by the point we're here nothing will have been lowered yet
		 */
		case THREE_ADDR_CODE_SYSTEM_CALL_STMT:
		case THREE_ADDR_CODE_FUNC_CALL:
		case THREE_ADDR_CODE_INDIRECT_FUNC_CALL: {
			dynamic_array_t* parameters = &(instruction->parameters.function_call_parameters);
			for(int32_t i = 0; i < parameters->current_index; i++){
				three_addr_var_t* parameter = dynamic_array_get_at(parameters, i);

				//Only replace if they're different
				gvn_equivalent = get_gvn_equivalent_variable(table, parameter);
				if(parameter != gvn_equivalent){
					dynamic_array_set_at(parameters, gvn_equivalent, i);
					substitution_occured = TRUE;
				}
			}

			break;
		}

		case THREE_ADDR_CODE_PHI_STMT: {
			phi_parameter_array_t* phi_parameters = &(instruction->parameters.phi_parameters);
			for(int32_t i = 0; i < phi_parameters->current_index; i++){
				phi_parameter_t* parameter = get_phi_parameter_at_index(phi_parameters, i);

				//Only replace if they're different
				gvn_equivalent = get_gvn_equivalent_variable(table, parameter->variable);
				if(parameter->variable != gvn_equivalent){
					parameter->variable = gvn_equivalent;
					substitution_occured = TRUE;
				}
			}

			break;
	    }

		default: {
			break;
	 	}
	}

	return substitution_occured;
}


/**
 * Is the given phi function trivial? Here is the list of rules
 * that we will use to determine this:
 *
 * General rule for determining trivial phis:
 * 	1.) all operands are the same variable:
 * 		x_5 <- PHI([x_1, .L2], [x_1, .L3], [x_1, .L4]) 
 *  2.) There is only one operand:
 *  	x_5 <- PHI([x_4, .L11])
 *  3.) There is more than one operand, and any number of operands
 *  	match the assignee
 *  	x_5 <- phi([x_5, .L12], [x_6, .L11], [x_6, .L7], [x_5, .L17])
 *
 * This function returns the trivial phi replacement variable if the phi
 * is trivial, and NULL if it is not
 */
static inline three_addr_var_t* find_trivial_phi_replacement(instruction_t* phi_function){
	/**
	 * Extract the parameters, initially the trivial phi replacement is NULL
	 */
	phi_parameter_array_t* parameters = &(phi_function->parameters.phi_parameters);
	three_addr_var_t* phi_replacement = NULL;

	for(int32_t i = 0; i < parameters->current_index; i++){
		phi_parameter_t* parameter = get_phi_parameter_at_index(parameters, i);

		/**
		 * From Case 3: if the phi parameter is equal to the assignee, then this
		 * may be trivial *IF* all other variables are the same
		 */
		if(variables_equal(parameter->variable, phi_function->operands.oir.assignee) == TRUE){
			continue;
		}

		/**
		 * Now if we get here and the phi replacement is still NULL, this is the
		 * first variable that we've seen. We'll store this variable in it
		 */
		if(phi_replacement == NULL){
			phi_replacement = parameter->variable;
			continue;
		}

		/**
		 * From case 1/case 2: If we have a variable mismatch, then this
		 * phi function is not trivial because we have more than one different
		 * kind of parameter that is *NOT* the assignee. We'll return NULL to
		 * denote this
		 */
		if(variables_equal(phi_replacement, parameter->variable) == FALSE){
			return NULL;
		}
	}

	/**
	 * If we make it down here then the phi is trivial so give back
	 * the replacement variable
	 */
	return phi_replacement;
}


/**
 * Perform the value numbering algorithm for one block. This algorithm
 * naturally reproduces itself in a recursive manner by traversing the dominator tree.
 * Traversing a dominator tree will naturally traverse the function in reverse post
 * order
 *
 * NOTE: this function is recursive
 *
 * Algorithm Dominator Value Numbering Traversal(block b):
 * 	for each phi node in b:
 * 		if phi node is trivial then:
 * 			remove it
 * 			continue
 *
 * 		set the value number as the assigned var name
 * 		add phi node to hash table
 *
 * 	for each assignment i:
 * 		get value numbers for each operand
 * 		if the expression(Ti) has been computed before:
 * 			replace the operation i with a copy from Ti
 * 		else:
 * 			insert a new value number into the table at the hash key location
 *
 * 	for each successor c of block b:
 * 		replace all phi node operands in c that were computed in this block with their value
 *
 * 	for each child c of block b in the dominator tree
 * 		Dominator Value Numbering Traversal(b)
 */
static u_int8_t global_value_number_block(value_numbering_table_t* table, basic_block_t* block){
	//Were we able to perform any value numbering? If so flag this as true
	u_int8_t simplification_occured = FALSE;

	/**
	 * 	for each phi node in b:
	 * 		if phi node is trivial then:
	 * 			set the value number to be the trivial phi replacement
	 * 			remove it
	 *
	 * 		else:
	 * 			set the value number as the assigned var name
	 * 			add phi instruction to hash table
	 *
	 * 	For a phi node to be redundant, all of the values inside of
	 * 	it have to be the exact same
	 */
	instruction_t* cursor = block->leader_statement;
	while(cursor != NULL && cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
		/**
		 * Attempt to find a trivial phi replacement. If this variable is not NULL, it
		 * means that this phi function has been made trivial and can be removed
		 */
		three_addr_var_t* trivial_phi_replacement = find_trivial_phi_replacement(cursor);
		if(trivial_phi_replacement != NULL) {
			dynamic_string_t value_name = dynamic_string_alloc();
			concatenate_value_name_string(cursor->operands.oir.assignee, &value_name);
			add_value_number_expression(table, trivial_phi_replacement, &value_name);

			/**
			 * This phi statement is useless, so we can delete it
			 */
			instruction_t* temp = cursor;
			cursor = cursor->next_statement;
			delete_statement(temp);

		/**
		 * Otherwise the phi statement is not trivial, so we will need to generate a value
		 * name for it and save the entire phi function in the table
		 */
		} else {
			dynamic_string_t textual_key = dynamic_string_alloc();
			generate_gvn_key_for_instruction(cursor, &textual_key);
			add_value_number_expression(table, cursor->operands.oir.assignee, &textual_key);

			cursor = cursor->next_statement;
		}
	}
	
	/**
	 * Now that we've done everything that need be done for the phi function,
	 * we will go through and use global value numbering on every statement
	 * that we consider to be eligible. 
	 */
	while(cursor != NULL){
		/**
		 * We're only going to attempt to search for this if it's actually eligible.
		 * If it is not, we will still perform value name substitution, but we will
		 * not store anything in the hashtable
		 */
		if(is_statement_eligible_for_value_numbering(cursor) == TRUE){
			/**
			 * First we will use the value numberer itself to 
			 * perform all necessary substitutions to variables inside
			 * of the expression
			 */
			simplification_occured |= perform_gvn_variable_substitutions(table, cursor);

			/**
			 * Once we end up down here, we know that we have something that
			 * is worth considering for us. We will now get the value name
			 * for this instruction to see if it has already been computed 
			 * before
			 */
			dynamic_string_t textual_string = dynamic_string_alloc();

			//Generate the value name
			generate_gvn_key_for_instruction(cursor, &textual_string);

			//Can we find the result in the table?
			three_addr_var_t* found_result = lookup_value_number_expression(table, &textual_string);

			/**
			 * Option 1: we've found it, so this is a redundant computation. Instead of 
			 * doing this computation, we will replace the result with a copy from the
			 * found result into this value
			 *
			 * Important caveat: if the assignee of this instruction is found to be setting
			 * condition codes then we cannot do any simplification because we'd trample
			 * the condition codes if we did
			 */
			if(found_result != NULL && cursor->operands.oir.assignee->sets_cc == FALSE){
				//This is now an assignment statement
				cursor->statement_type = THREE_ADDR_CODE_ASSN_STMT;

				//Null out everything else just to be safe
				cursor->operands.oir.operand2 = NULL;
				cursor->operands.oir.source_address_expression = INITIALIZE_NULL_ADDRESS_OPERANDS;
				cursor->operands.oir.destination_address_expression = INITIALIZE_NULL_ADDRESS_OPERANDS;
				cursor->operands.oir.constant_operand = NULL;
				cursor->op = BLANK;

				//This should just be operan one now
				cursor->operands.oir.operand1 = found_result;

				/**
				 * Now we can use the textual string again to create a new 
				 * record that makes sure any future instructions that use
				 * the assignee here can instead use the result that we got
				 */
				clear_dynamic_string(&textual_string);
				concatenate_value_name_string(cursor->operands.oir.assignee, &textual_string);

				//Now we can add this to the table for future reference
				add_value_number_expression(table, found_result, &textual_string);

				//Flag that we did do a simplification
				simplification_occured = TRUE;

			/**
			 * Option 2: we've found nothing, so this is a brand new computation. We will 
			 * need to account for this by adding a new value name inside of the hash table
			 * for future passes
			 */
			} else {
				add_value_number_expression(table, cursor->operands.oir.assignee, &textual_string);
			}

		/**
		 * Otherwise, it is not eligible but we can still perform value name subsitution on this. 
		 * The value name is stored inside of the variable itself and is linked internally
		 */
		} else {
			simplification_occured |= perform_gvn_variable_substitutions(table, cursor);
		}

		//Always bump up to the next statement
		cursor = cursor->next_statement;
	}

	/**
	 * For each successor of this block, we will replace any/all values 
	 * in the underlying phi functions with their value names that
	 * we've computed in this block
	 *
	 * NOTE: by the time we get here, we know that all edges are real edges, so
	 * we don't need to worry about filtering by virtual edges
	 */
	for(int32_t i = 0; i < block->successors.current_index; i++){
		//Grab the successor
		basic_block_t* successor = get_edge_at_index(&(block->successors), i)->block;

		//Grab a leader statement
		instruction_t* phi_cursor = successor->leader_statement;

		//Run through every instruction that is a phi statement
		while(phi_cursor != NULL && phi_cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
			//Perform them and do the bitwise update
			simplification_occured |= perform_gvn_variable_substitutions(table, phi_cursor);

			//Bump the cursor up
			phi_cursor = phi_cursor->next_statement;
		}
	}

	/**
	 * For each child c of the block in the *dominator* tree, we will
	 * invoke this same algorithm recursively
	 */
	for(int32_t i = 0; i < block->dominator_children.current_index; i++){
		//Extract the dominator chid
		basic_block_t* dominator_child = dynamic_array_get_at(&(block->dominator_children), i);

		/**
		 * Recursively explore this one next. If we notice that this child
		 * block had some simplification occur, then we'll set the flag using
		 * bitwise or
		 */
		simplification_occured |= global_value_number_block(table, dominator_child);
	}

	//Return whether or not we did any simplifying
	return simplification_occured;
}


/**
 * Estimate the keyspace that we'll need for a given function
 * by tallying up the number of instructions that the function contains.
 * This is a very rough estimate, it's just designed to help us
 * avoid allocating tons of space
 */
static inline u_int32_t estimate_value_numbering_keyspace_for_function(dynamic_array_t* function_blocks){
	//Initially we have nothing
	u_int32_t keyspace = 0;

	//Run through every block in the function
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* function_block = dynamic_array_get_at(function_blocks, i);

		//Tally up the total instructions
		keyspace += function_block->number_of_instructions;
	}

	/**
	 * If we find that we have less than a certain
	 * number of instructions, we'll do nothing because
	 * we expect to not be value numbering here. However
	 * if we exceed the threshold, we will double the
	 * keyspace to try and cut done on collisions
	 */
	if(keyspace <= INSTRUCTION_NUMBER_THRESHOLD){
		return keyspace;
	} else {
		//There are 4 potential variables for each instruction
		return keyspace * 4;
	}
}


/**
 * Perform a global value numbering pass to determine if there are any redundant computations. This relies on
 * everything being in SSA form which OIR uses by default. We will also need the dominator tree and the ability
 * to traverse in reverse post order. We will be using the SSA names as the value numbers themselves inside of our
 * contextual strings
 *
 * Algorithm Dominator Value Numbering Traversal(block b):
 * 	for each phi node in b:
 * 		set the value number as the assigned var name
 * 		add phi node to hash table
 *
 * 	for each assignment i:
 * 		get value numbers for each operand
 * 		if the expression(Ti) has been computed before:
 * 			replace the operation i with a copy from Ti
 * 			associate the value number with Ti
 * 		else:
 * 			insert a new value number into the table at the hash key location
 * 			record that new value number for Ti
 *
 * 	for each successor c of block b:
 * 		replace all phi node operands in c that were computed in this block with their value
 *
 * 	for each child c of block b in the dominator tree
 * 		Dominator Value Numbering Traversal(b)
 *
 * We will be using the full SSA variable names as their given value numbers inside of this algorithm. For temporary
 * variables, their temp var number(which is guaranteed unique across the entire program) will be used as the value
 * number. This should avoid any/all collisions that we may face
 *
 * For right now, we will limit the value numbering to non-constant operations. In the future we will probably
 * expand this to include constants as well
 */
static u_int8_t global_value_numbering_pass(basic_block_t* function_entry_block, dynamic_array_t* function_blocks){
	//Estimate the keyspace first
	u_int32_t keyspace = estimate_value_numbering_keyspace_for_function(function_blocks);

	//If we are below the threshold, we'll skip this function as it almost certainly isn't worth it
	if(keyspace <= INSTRUCTION_NUMBER_THRESHOLD){
		return FALSE;
	}

	//Otherwise we can allocate our hash table
	value_numbering_table_t numbering_table = value_numbering_table_alloc(keyspace);
	
	//Invoke the value numberer with the function entry block as our starting point
	u_int8_t simplification_occured = global_value_number_block(&numbering_table, function_entry_block);

	//Destroy the table once down
	value_numbering_table_dealloc(&numbering_table);

	//Give back whether or not we did anything
	return simplification_occured;
}


/**
 * Remove all phi parameters for all phi functions in the target block
 * with the given block. This will often leave trivial phi functions
 * that need to be cleaned up by a later trivial phi removal pass
 */
static inline void remove_all_phi_parameters_with_given_block(basic_block_t* target, basic_block_t* given){
	instruction_t* phi_cursor = target->leader_statement;
	while(phi_cursor != NULL && phi_cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
		remove_parameter_with_block(&(phi_cursor->parameters.phi_parameters), given);
		phi_cursor = phi_cursor->next_statement;
	}
}


/**
 * Convert the given conditional move statement into a regular assignment expression in the event
 * that we are able to trace our way up the block and determine the state of the flags that this
 * move statement relies on.
 *
 * NOTE: this function returns TRUE if the conditional move could be converted into an assignment
 * and FALSE if it could not. We assume that most of these will not be convertible
 */
static u_int8_t eliminate_conditional_move_if_possible(instruction_t* conditional_move_statement){
	/**
	 * Extract the block and the variable that we explicitly rely on
	 */
	basic_block_t* block = conditional_move_statement->block_contained_in;
	three_addr_var_t* relies_on = conditional_move_statement->relies_on;

	/**
	 * We will now use the cursor to trace our way up the block and attempt
	 * to find the "relies_on" statement that is setting the flags. We should
	 * always be able to find this, and will panic the compiler if we cannot
	 * or if we find something else that clobbers flags along the way
	 */
	instruction_t* cursor = conditional_move_statement->previous_statement;
	instruction_t* flag_setting_statement = NULL;
	while(cursor != NULL){
		/**
		 * If these two values are equal then we are all set, and we can jump
		 * out of the search at this point
		 */
		if(variables_equal(cursor->operands.oir.assignee, relies_on) == TRUE){
			flag_setting_statement = cursor;
			break;
		}

		/**
		 * Fail case - we have an instruction that clobbers condition codes but
		 * it's not what we rely on. This is a sign of a big issue and should
		 * result in a panic
		 */
		if(does_OIR_statement_alter_flags(cursor) == TRUE){
			trigger_ice_panic("RFLAGS register trampling detected in conditional move reduction");
		}

		cursor = cursor->previous_statement;
	}

	/**
	 * Fail case - we searched the whole block and never found anything that sets flags.
	 * This again is a sign of a large issue and will be a panic
	 */
	if(flag_setting_statement == NULL){
		trigger_ice_panic("Unable to find flag setting statement within block for conditional move statement");
	}

	/**
	 * Final fail case - we found it but this statement does not set flags at all. This
	 * means that the conditional move is at the mercy of whatever other statements set
	 * flags before this and is therefore invalid
	 */
	if(does_OIR_statement_set_branch_eligible_flags(flag_setting_statement) == FALSE){
		trigger_ice_panic("Conditional move was found to rely on non-flag setting statement");
	}

	/**
	 * Determine off the bat whether or not this statement uses floating point comparison. This
	 * will be important for simulating the CMOVE later on
	 */
	u_int8_t comes_from_fp_comparison = does_statement_use_fp_comparison(flag_setting_statement);

	/**
	 * Now we will simulate the execution of this flag setting statement if possible. The simulator
	 * will take care of all of this. If it is not possible to simulate(we expect that to happen most
	 * of the time), then we will just get out now
	 */
	simulated_flags_t flags = simulate_instruction_flags_after_execution(flag_setting_statement);	
	if(flags.simulation_possible == FALSE){
		return FALSE;
	}

	/**
	 * We're now able to simulate the result using everything that we've predetermined. Then based
	 * on the given result's type we will create the appropriate assignment instruction
	 */
	simulated_execution_result_t simulated_result = simulate_conditional_move_given_flags(conditional_move_statement, comes_from_fp_comparison, flags.flag_register);
	instruction_t* new_assignment = NULL;
	switch(simulated_result.result_type){
		/**
		 * Variable result will have us creating an assignment instruction
		 */
		case RESULT_TYPE_VAR: {
			new_assignment = emit_assignment_instruction(conditional_move_statement->operands.oir.assignee,
														simulated_result.value.variable_value,
														conditional_move_statement->line_number);
			break;
		}

		/**
		 * Constant result will have us creating a constant assignment
		 */
		case RESULT_TYPE_CONST: {
			new_assignment = emit_assignment_with_const_instruction(conditional_move_statement->operands.oir.assignee,
																	simulated_result.value.constant_value,
																	conditional_move_statement->line_number);
			break;
		}

		/**
		 * This somehow failed which should be impossible by this stage in the pipeline, so
		 * panic and get out 
		 */
		case RESULT_TYPE_NONE: {
			trigger_ice_panic("Simulation of conditional move failed");
			return FALSE;
	   	}
	}

	/**
	 * Now that we're done, we can insert the new assignment and remove the old
	 * conditional move expression entirely
	 */
	insert_instruction_before_given(new_assignment, conditional_move_statement);
	delete_statement(conditional_move_statement);
	return TRUE;
}


/**
 * Eliminate the given branch if possible. To do this, we'll need to trace up
 * the block to find the statement that this branch "relies on". If we are able
 * to prove what flags that statement will set via a simulation, then we will
 * be able to determine what path the branch will always take, and eliminate the branch
 * accordingly
 *
 * NOTE: this function returns TRUE if the branch could be eliminated, and FALSE if not.
 * There is no issue if the branch cannot be eliminated - most branches cannot be
 */
static u_int8_t eliminate_branch_if_possible(instruction_t* branch_statement){
	/**
	 * Extract the block that we're in and the variable that we rely on
	 */
	basic_block_t* block = branch_statement->block_contained_in;
	three_addr_var_t* relies_on_var = branch_statement->relies_on;

	/**
	 * We will now need to crawl our way up the block looking for where this
	 * "relies on" variable was set. It should be the assignee of some other
	 * statement. We only search for this locally within the block
	 */
	instruction_t* cursor = branch_statement->previous_statement;
	instruction_t* flag_setting_statement = NULL;
	while(cursor != NULL){
		/**
		 * If we find a statement where the assignee is equal to what we rely
		 * on then we've found it
		 */
		if(variables_equal(relies_on_var, cursor->operands.oir.assignee) == TRUE){
			flag_setting_statement = cursor;
			break;
		}

		/**
		 * Sanity check: if this is not the statement that we're relying on to set
		 * the flags for branching *BUT* it still tramples the flags in some way,
		 * that means that we've got an issue
		 */
		if(does_OIR_statement_alter_flags(cursor) == TRUE){
			trigger_ice_panic("RFLAGS register trampling detected in branch reduction");
		}

		cursor = cursor->previous_statement;
	}

	/**
	 * We made it here and we never found the statement that sets the flags. 
	 * At this point we just quit, it's not worth more searching
	 */
	if(flag_setting_statement == NULL){
		trigger_ice_panic("Branch was found to have no statement that sets flags for it within the current block");
	}

	/**
	 * Validate that the statement that is allegedly setting these flags not only
	 * sets the flags, but sets them in a way that s eligible for branching
	 */
	if(does_OIR_statement_set_branch_eligible_flags(flag_setting_statement) == FALSE){
		trigger_ice_panic("Branch was found to rely on statement that cannot adequately the RFLAGS register");
	}

	/**
	 * VERY IMPORTANT - we need to determine whether this flag setting statement uses FP comparison
	 * or not. This is exteremely important when it comes to the branch simulation down the road
	 */
	u_int8_t comes_from_fp_comparison = does_statement_use_fp_comparison(flag_setting_statement);

	/**
	 * If we make it to here, we now have a branch statement and the statement that sets the flags 
	 * for this given branch statement. There is now a chance that we can cheaply determine
	 * whether or not we know what path this branch will always take
	 */
	simulated_flags_t simulation_result = simulate_instruction_flags_after_execution(flag_setting_statement);

	/**
	 * If we find that it's impossible to simulate this bail out now, returning FALSE so that
	 * the caller knows that we didn't change anything
	 */
	if(simulation_result.simulation_possible == FALSE){
		return FALSE;
	}

	/**
	 * If we get here, then we know that it is in fact possible to simulate
	 * the execution of this branch. We will use the flags that we got from 
	 * the given simulation to make this branch determination
	 */
	basic_block_t* result_block = simulate_branch_execution_given_flags(branch_statement, comes_from_fp_comparison, simulation_result.flag_register);

	/**
	 * Now that we have our result block in hand, we know what we're going to be jumping to. We will need to
	 * update the successors of this block with this knowledge, and replace the branch with a direct jump
	 */
	basic_block_t* if_block = branch_statement->branch_info.if_block;
	basic_block_t* else_block = branch_statement->branch_info.else_block;

	/**
	 * First option is that the result is equal to the IF block. This means
	 * that the else block is no longer a successor of the block that we're
	 * in currently
	 */
	if(result_block == if_block){
		delete_successor(block, else_block);
		remove_all_phi_parameters_with_given_block(else_block, block);

	/**
	 * Second option is that the result is equal to the ELSE block. This means
	 * that the if block is no longer a successor of the block that we're
	 * currently in
	 */
	} else {
		delete_successor(block, if_block);
		remove_all_phi_parameters_with_given_block(if_block, block);
	}

	/**
	 * Emit the unconditional jump to our result block, insert it before the branch,
	 * and then delete the branch entirely and give back TRUE to signify that we were
	 * able to eliminate a branch
	 */
	instruction_t* jump_to_result = emit_jmp_instruction(result_block);
	insert_instruction_before_given(jump_to_result, branch_statement);
	delete_statement(branch_statement);
	return TRUE;
}


/**
 * Eliminate the given indirect jump if possible. To do this, we'll need to trace
 * our way from the jump back up to where the original value was assigned. If we
 * find that this value is a constant, then we will be able to simulate the outcome
 * of the jump statement
 *
 * This function returns TRUE if we could eliminate the indirect jump and false if not
 */
static u_int8_t eliminate_indirect_jump_if_possible(instruction_t* indirect_jump){
	/**
	 * Extract the value that we "rely on", which is really just the index in the
	 * given addressing expression for our jump statement
	 */
	basic_block_t* block = indirect_jump->block_contained_in;
	three_addr_var_t* relies_on = indirect_jump->operands.oir.destination_address_expression.address_operand2;

	/**
	 * The offset for a switch statement is the amount by which we need to cut down the input
	 * value so that it's within our range. The offset may be negative. We will need to find
	 * this to accurately simulate
	 */
	int32_t offset = 0;

	/**
	 * We will now crawl up the block to attempt to find the binary operation statement that this
	 * switch input relies on. We will crawl our way up the block attempting to find a binary
	 * operation with constant statement. This will tell us the offset. In the event that we don't
	 * find it, that means that the offset is 0
	 */
	instruction_t* cursor = indirect_jump->previous_statement;
	while(cursor != NULL){
		/**
		 * If the assignee and the relies on are not equal then this can't be what
		 * we're looking for so keep searching
		 */
		if(variables_equal(cursor->operands.oir.assignee, relies_on) == FALSE){
			cursor = cursor->previous_statement;
			continue;
		}

		/**
		 * If we are seeing a bin op with const statement, then we know that this is our
		 * adjustment. We will update the offset and the "relies_on" to be the values from
		 * this binary operation. If we do not find this, then we know that the offset must be 0
		 */
		if(cursor->statement_type == THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT){
			offset = cursor->operands.oir.constant_operand->constant_value.signed_integer_constant;
			relies_on = cursor->operands.oir.operand1;
		}

		break;
	}

	/**
	 * Now that we have the offset in hand, let's see if we're able to simulate the value of
	 * the switch input after the given offset. If we are not able to simulate this(quite common),
	 * then we just return FALSE now
	 */
	simulated_flags_t input_simulation_result = simulate_value_after_offset_adjustment(block, relies_on, offset);
	if(input_simulation_result.simulation_possible == FALSE){
		return FALSE;
	}

	/**
	 * Simulate the execution of this indirect jump statement using the result that we now have
	 */
	basic_block_t* result_block = simulate_indirect_jump_execution(indirect_jump, input_simulation_result.simulated_value);

	/**
	 * Once we have the result block in hand, we need to unlink every successor that is *NOT* the given result block from
	 * the current block. We'll need to use a temporary edge set to hold onto all of the successors because we'll be
	 * actively deleting from the original list
	 */
	edge_set_t successors = clone_edge_set(&(block->successors));
	for(int32_t i = 0; i < successors.current_index; i++){
		cfg_edge_t* successor = get_edge_at_index(&successors, i);

		/**
		 * If it's the result block we will skip it as that is still a successor
		 */
		if(successor->block == result_block){
			continue;
		}

		/**
		 * Completely unlink these two blocks
		 */
		delete_successor(block, successor->block);
		remove_all_phi_parameters_with_given_block(successor->block, block);
	}

	edge_set_dealloc(&successors);

	/**
	 * The indirect jump and the jump table are now entirely useless. We will deallocate the
	 * jump table and the given indirect jump statement
	 */
	jump_table_dealloc(block->jump_table);
	block->jump_table = NULL;
	delete_statement(indirect_jump);

	/**
	 * Emit the final unconditional jump to our result, add it and then
	 * return TRUE because we were able to simulate
	 */
	instruction_t* jump_to_result = emit_jmp_instruction(result_block);
	add_statement(block, jump_to_result);
	return TRUE;
}


/**
 * Ollie's control flow eliminator relies on our ability to trace the values that the given control flow
 * relies on back up the chain to some predetermined state. This could be a constant value, or it could
 * be a comparison with two identical operands. Based on this, we may be able to simulate the flags that
 * a branch might go on, or simulate the value that an indirect jump may use for its calculation
 *
 * In the event that we do eliminate any control flow, we will return TRUE from this function. It is the caller's responsibility
 * to then do any other passes that they deem necessary such as mark and sweep, clean, control flow relation recalcuation, etc
 */
static inline u_int8_t eliminate_control_flow_in_function(dynamic_array_t* function_blocks){
	/**
	 * Did we perform any branch elimination? By default assume no
	 */
	u_int8_t elimination_occurred = FALSE;

	/**
	 * Run through every single function block hunting for ones that end in branches
	 */
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* function_block = dynamic_array_get_at(function_blocks, i);

		/**
		 * Run through every instruction starting at the top attempting to simulate
		 * them all here
		 */
		instruction_t* cursor = function_block->leader_statement;
		while(cursor != NULL){
			/**
			 * Preemptively grab the next statement pointer here. We will
			 * use this to advance our cursor later on
			 */
			instruction_t* next_statement = cursor->next_statement;

			switch(cursor->statement_type){
				/**
				 * Let the helper determine if we are able to convert this conditional
				 * move statement into a regular move statement via flags simulation
				 */
				case THREE_ADDR_CODE_CONDITIONAL_MOVEMENT_STMT: {
					elimination_occurred |= eliminate_conditional_move_if_possible(cursor);
					break;
				}

				/**
				 * Let the helper determine if we are able to eliminate this
				 * branch statement. Maintian the elimination occurred flag
				 * to keep track of what we've done
				 */
				case THREE_ADDR_CODE_BRANCH_STMT: {
					elimination_occurred |= eliminate_branch_if_possible(cursor);
					break;
				}

				/**
				 * Let the helper determine if we are able to eliminate this indirect
				 * jump statement. Indirect jumps come from handles, switches or in statements
				 * and have jump tables accompanying them
				 */
				case THREE_ADDR_CODE_INDIRECT_JUMP_STMT: {
					elimination_occurred |= eliminate_indirect_jump_if_possible(cursor);
					break;
				}

				default: {
					break;
				}
			}

			/**
			 * Use the stored next statement to advance to the next value
			 */
			cursor = next_statement;
		}
	}

	return elimination_occurred;
}


/**
 * Perform control flow elimination over the entire set of function blocks. Control flow
 * elimination in ollie is made possible when we are able to successfully simulate the state
 * of the running program in the leadup to a control flow statement. If we are able to do
 * this, then we can know for sure which path the control flow will always take and
 * eliminate the conditional flow entirely.
 *
 * Control flow elimination utilitizes a standard "while(change)" pattern that ensures that
 * we eliminate all possible control flow. We will keep running pass after pass until the 
 * CFG is in its most reduced form
 */
static inline void perform_control_flow_elimination(dynamic_array_t* function_blocks, basic_block_t* function_entry, basic_block_t* function_exit){
	/**
	 * By default assume that no elimination has happened
	 */
	u_int8_t elimination_occurred = FALSE;

	/**
	 * Loop until we get a run where no branch elimination occurred
	 */
	while(TRUE){
		/**
		 * Let the helper eliminate all possible control flow that it can see in this function. In the
		 * event that nothing was eliminated, we will break out of the loop and exit
		 */
		u_int8_t control_flow_elimination_occurred = eliminate_control_flow_in_function(function_blocks);
		if(control_flow_elimination_occurred == FALSE){
			break;
		}

		/**
		 * Update the overall elimination flag so that we'll know if we
		 * did any elimination upon leaving this loop
		 */
		elimination_occurred |= control_flow_elimination_occurred;

		/**
		 * If elimination did occur, there is a good chance that a bunch of phi functions
		 * have been made entirely redundant. As such, we'll go through and clean up
		 * any redundant phi functions now. This is only the first pass that does this. There
		 * will be 2 other passes for phi function elimination in the mark and sweep pass and
		 * the branch reduction pass
		 */
		remove_all_trivial_phi_functions(function_blocks);

		/**
		 * If we make it here then we were able to eliminate at least 1 control flow statement from the function CFG.
		 * Control flow elimination changes successor/predecessor relationships, and will corrupt existing dominance and control
		 * flow relations. We will now do a 3-step process to remediate all of this
		 *
		 * Step 1: we have altered the control flow in at least one way, possibly more, if we have done
		 * a control flow elimination. Before going forward we'll need to recompute all of the control flow 
		 * relations based on this new CFG
		 */
		recompute_all_control_flow_relations_for_function(function_blocks, function_entry, function_exit);

		/**
		 * Step 2: Since we were able to remove some control flow, odds are that there are some statements that used
		 * to be used for said control flow that are now useless. We will run a mark and sweep pass to eliminate
		 * all orphaned statements
		 */
		perform_mark_and_sweep_pass(function_blocks, function_entry, function_exit);

		/**
		 * Step 3: After we've removed dead code, we may end up with blocks that could
		 * be compressed further. We will run a branch reduction pass to eliminate
		 * unneccessary control flow
		 */
		perform_branch_reduction_pass(function_blocks, function_entry, function_exit);
	}

	/**
	 * Once we've reached a stable equilibrium on the CFG, in the event that we did have any
	 * elimination at all, we'll want to reorder our function blocks entirely to make sure
	 * that dead or empty blocks do not show up anymore. We'll save cycles by only doing this
	 * at the very end
	 */
	if(elimination_occurred == TRUE){
		order_function_blocks(function_blocks, function_entry);
	}
}


/**
 * To run the instruction simplifier we will go in a do-while loop until the "simplifier_pass" returns
 * FALSE. Returning FALSE means that nothing changed during that run of the simplifier. Between each
 * run we will wipe out and reset all of the use counts for this function
 */
static inline void run_simplifier(dynamic_array_t* function_blocks, basic_block_t* function_entry){
	do {
		populate_use_counts_for_function(function_blocks);
	} while(simplifier_pass(function_entry) == TRUE);
}


/**
 * Centralized helper to tell us if an operation within a branching block is going
 * to be allowed for CMOV optimization
 */
static inline u_int8_t is_operation_cmov_optimization_valid(instruction_t* instruction){
	switch(instruction->instruction_type){
		case THREE_ADDR_CODE_BIN_OP_STMT:
		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:{
			if(instruction->op != F_SLASH && instruction->op != MOD){
				return TRUE;
			} else {
				return FALSE;
			}
		}

		case THREE_ADDR_CODE_FUNC_CALL:
		case THREE_ADDR_CODE_INDIRECT_FUNC_CALL:
		case THREE_ADDR_CODE_ASM_INLINE_STMT:
		case THREE_ADDR_CODE_MEMORY_COPY_STATEMENT:
		case THREE_ADDR_CODE_STORE_STATEMENT:
		case THREE_ADDR_CODE_LOAD_STATEMENT:
		case THREE_ADDR_CODE_INITIALIZER_STMT:{
			return FALSE;
		}
	
		default:{
			return TRUE;
		}
	}
}


/**
 * Is the given branching block valid for the conditional move optimization? To verify this we need
 * to ensure that no instructions have branch external side effects *OR* instructions that may rely
 * on the execution order of a branch. We are pretty restrictive here - we will stop optimizing if
 * we see loads, stores, initializers, division, modulo, function calls, etc.
 *
 * For example:
 *
 * 	if(x == 0){
 * 		result = 3;
 * 	} else if(10 / x == 2){
 * 		result = 4;
 * 	} else {
 * 		result = 5;
 * 	}
 *
 * This is not safe to reorder because of the division operation
 */
static inline u_int8_t is_branching_block_valid_for_cmov_optimization(basic_block_t* branching_block){
	/**
	 * We don't want multiple entries into this branching block itself. The block will
	 * however have more than one successor
	 */
	if(branching_block->predecessors.current_index > 1){
		return FALSE;
	}

	/**
	 * Make sure that this isn't somehow self-referential or loop shaped. Remember that we
	 * may have a function entry block here, in which case the predecessor count would be 0,
	 * so only check if we actually have predecessors
	 */
	if(branching_block->predecessors.current_index == 1){
		basic_block_t* lone_predecessor = get_edge_at_index(&(branching_block->predecessors), 0)->block;
		if(lone_predecessor == branching_block){
			return FALSE;
		}
	}

	/**
	 * Now let's crawl through all of the instructions and see if they're on the banned
	 * list or not
	 */
	instruction_t* cursor = branching_block->leader_statement;
	while(cursor != NULL){
		/**
		 * One failure is enough to toss the entire block and optimization
		 * attempt out for good
		 */
		if(is_operation_cmov_optimization_valid(cursor) == FALSE){
			return FALSE;
		}

		cursor = cursor->next_statement;
	}

	/**
	 *  If we survived all the way down here then this worked
	 */
	return TRUE;
}


/**
 * Is the given predecessor block valid for branch assignment folding into conditional moves? 
 *
 * Our criteria for this is as follows:
 * 	1.) Each block must have one successor and one predecessor only
 * 	2.) The only non-jump instruction must be an assignment or constant assignment
 * 		instruction
 * 	3.) The assigned variable must be the parameter that we're looking for
 */
static inline u_int8_t is_phi_block_valid_for_assignment_branch_reduction(basic_block_t* phi_block, three_addr_var_t* target_variable){
	/**
	 * If this phi block has more than one predecessor itself, this isn't
	 * going to work because we don't have the kind of if-else-if funnel that we're
	 * looking for
	 */
	if(phi_block->predecessors.current_index != 1){
		return FALSE;
	}

	/**
	 * Let's also make sure that the phi block's predecessor is not itself. It would
	 * be unusual for this to happen but having it happen would trigger
	 * some weird shenanigans
	 */
	basic_block_t* lone_predecessor = get_edge_at_index(&(phi_block->predecessors), 0)->block;
	if(lone_predecessor == phi_block){
		return FALSE;
	}

	/**
	 * If we have more than one successor, then this also
	 * isn't eligible because again we don't have the funnel
	 * shape that we are looking for
	 */
	if(phi_block->successors.current_index != 1){
		return FALSE;
	}

	/**
	 * Following this we need to determine if the contents of the block
	 * itself are eligible for this kind of optimization. These 
	 * go as follows:
	 *
	 * 1.) The very last instruction is a direct jump to our candidate block
	 * 2.) The block has a final non-temporary variable assignment with a viable type for this
	 * 3.) The block takes no other actions besides these
	 *
	 * The last line is specifically important to avoid side effects of doing this
	 */
	instruction_t* cursor = phi_block->exit_statement;

	/**
	 * Check 1: exit statement must be an unconditional jump to 
	 * our candidate block
	 */
	if(cursor->statement_type != THREE_ADDR_CODE_JUMP_STMT){
		return FALSE;
	}

	/**
	 * Check 2: the second to last instruction is a non-temporary variable assignment
	 * with a type that we specifically support for conditional movement
	 */
	cursor = cursor->previous_statement;
	if(cursor == NULL){
		return FALSE;
	}

	/**
	 * If they aren't assignment expressions then we're done
	 */
	if(cursor->statement_type != THREE_ADDR_CODE_ASSN_STMT && cursor->statement_type != THREE_ADDR_CODE_ASSN_CONST_STMT){
		return FALSE;
	}

	/**
	 * Now let's see if we're able to invalidate the assignee's variable type or the actual type of the variable itself
	 */
	if(is_type_conditional_move_compatible(cursor->operands.oir.assignee->type) == FALSE){
		return FALSE;
	}

	/**
	 * Make sure that the variable being assigned is what we're after
	 */
	if(variables_equal(target_variable, cursor->operands.oir.assignee) == FALSE){
		return FALSE;
	}

	/**
	 * Check 3: verify that there is nothing else in this block besides the
	 * assignment to our variable. That means that at this point, we should
	 * see nothing here
	 */
	cursor = cursor->previous_statement;
	if(cursor != NULL){
		return FALSE;
	}

	/**
	 * If we've survived all the way to down here, then we are good
	 */
	return TRUE;
}


/**
 * Find and validate all of the branching blocks within the given phi statement. This general
 * algorithm makes use of the reverse dominance frontier of each of the phi blocks. Remember
 * that the reverse dominance frontier is the set of all blocks that are barely not postdominated
 * by the current block. This will help us to identify the branching blocks that lead up to the
 * given phi parameters. This
 *
 * Algorithm:
 * 	exit = phi block
 * 	entry = IDOM(exit)
 *
 * 	branching_blocks = {}
 * 	worklist = {}
 *
 * 	for each phi parameter:
 * 		source_block = phi parameter's block
 *
 * 		if block has a branch:
 * 			block is invalid - we do not consider branches as phi params for this
 * 		else:
 * 			validate the non-branching block
 *
 * 			for each block in the RDF of the source block:
 * 				add the RDF block to worklist
 *
 * 	while worklist is not empty:
 * 		block = remove from worklist
 * 		
 * 		if block in branching_blocks:
 * 			continue
 *
 * 		if the block is not dominated by the entry block:
 * 			fail out - this is invalid
 *
 * 		validate the branching block
 *
 * 		add blocks to branching blocks
 *
 * 		if block == entry:
 * 			continue
 *
 * 		for block in this block's RDF:
 * 			add block to worklist
 *
 * We will also be performing branching block vlaidations and regular phi block validations along the way
 * whilst doing this
 */
static u_int8_t traverse_and_validate_region_blocks(instruction_t* phi_statement, dynamic_array_t* branching_blocks){
	/**
	 * We'll need a worklist, the merge(phi) block and the entry block
	 * which should come as the IDOM
	 */
	dynamic_array_t worklist = dynamic_array_alloc();
	basic_block_t* exit_block = phi_statement->block_contained_in;
	basic_block_t* entry_block = exit_block->dominator_info.immediate_dominator;

	/**
	 * For each phi parameter, if the block has a branch, we'll add it to the worklist. Otherwise,
	 * we'll run through the RDF of that block and add it to the worklist
	 */
	phi_parameter_array_t* phi_parameters = &(phi_statement->parameters.phi_parameters);
	for(int32_t i = 0; i < phi_parameters->current_index; i++){
		/**
		 * Extract the parameter and its associated block
		 */
		phi_parameter_t* phi_parameter = get_phi_parameter_at_index(phi_parameters, i);
		basic_block_t* phi_parameter_block = phi_parameter->block;

		/**
		 * If a phi parameter block(that is a block that a phi parameter references) ends
		 * in a branch, then this optimization is not going to work. We'll fail out here
		 */
		if(does_block_end_in_branch(phi_parameter_block) == TRUE){
			dynamic_array_dealloc(&worklist);
			return FALSE;

		/**
		 * Otherwise if the block ends in an unconditional jump then this should
		 * be our phi block. We will validate this and then add everything in its
		 * reverse dominance frontier
		 */
		} else if(does_block_end_in_unconditional_jump(phi_parameter_block) == TRUE){
			/**
			 * If we are unable to validate this phi block then we fail out right here
			 */
			if(is_phi_block_valid_for_assignment_branch_reduction(phi_parameter_block, phi_parameter->variable) == FALSE){
				dynamic_array_dealloc(&worklist);
				return FALSE;
			}

			/**
			 * Now that we know the block is valid, we will add each of the blocks in its
			 * reverse dominance frontier to the worklist
			 */
			for(int32_t j = 0; j < phi_parameter_block->reverse_dominance_frontier.current_index; j++){
				basic_block_t* rdf_block = dynamic_array_get_at(&(phi_parameter_block->reverse_dominance_frontier), j);
				dynamic_array_add(&worklist, rdf_block);
			}

		/**
		 * This is a final sanity check. If we get here, we may have a block that
		 * ends in a user defined jump or an indirect jump. Either way, we don't 
		 * want to be messing with those in this algorithm, so we'll
		 * exit out
		 */
		} else {
			dynamic_array_dealloc(&worklist);
			return FALSE;
		}
	}

	/**
	 * So long as the worklist is not empty we keep iterating
	 */
	while(dynamic_array_is_empty(&worklist) == FALSE){
		basic_block_t* current = dynamic_array_delete_from_back(&worklist);

		/**
		 * If we already have this as a branching block then skip ahead
		 */
		if(dynamic_array_contains(branching_blocks, current) != NOT_FOUND){
			continue;
		}

		/**
		 * If this branching block is not strictly dominated by the entry
		 * block then we have some other entry into the region, and the
		 * whole region is invalid
		 */
		if(does_block_dominate_given(entry_block, current) == FALSE){
			dynamic_array_dealloc(&worklist);
			return FALSE;
		}

		/**
		 * Another check - if the branching block is not strictly postdominated
		 * by the exit block then this entire region is also invalid because we
		 * must have some other exit point somewhere
		 */
		if(does_block_postdominate_given(exit_block, current) == FALSE){
			dynamic_array_dealloc(&worklist);
			return FALSE;
		}

		/**
		 * If this block is not valid then toss the entire optimization out
		 */
		if(is_branching_block_valid_for_cmov_optimization(current) == FALSE){
			dynamic_array_dealloc(&worklist);
			return FALSE;
		}

		/**
		 * If we survived to down here, then this branching block is valid and
		 * we can add it to the set of all branching blocks
		 */
		dynamic_array_add(branching_blocks, current);

		/**
		 * If this is the entry block then we don't need to consider the RDF
		 */
		if(current == entry_block){
			continue;
		}

		/**
		 * Otherwise, we'll add everything else in this function's reverse dominance
		 * frontier to the worklist
		 */
		for(int32_t i = 0; i < current->reverse_dominance_frontier.current_index; i++){
			basic_block_t* rdf_block = dynamic_array_get_at(&(current->reverse_dominance_frontier), i);
			dynamic_array_add(&worklist, rdf_block);
		}
	}

	/**
	 * If we made it here then this whole thing worked and we will proceed with
	 * optimizing this into a series of conditional moves
	 */
	dynamic_array_dealloc(&worklist);
	return TRUE;
}


/**
 * Determine the variable that a given block resolves to and memoize the result. This
 * algorithm works by either:
 * 	1.) If we have a branching block, then we need to convert that branch into a conditional
 * 		move and the memoize(store) the result in our block hash set
 * 	2.) If we have a non-branching block, then we need to figure out what its edge resolves
 * 		to and again memoize(store) the result in our block hash set
 *
 * 	We maintain the first/last visited branch pointers 
 *
 * if block in block_values:
 * 	return block_values[block]
 *
 * if block in branching_blocks:
 * 		true_value = ResolveEdge(block.true_edge)
 * 		false_value = ResolveEdge(block.false_edge)
 *
 * 		//Trivial selection
 * 		if true_value == false_value:
 * 			result = true_value
 *
 * 		else:
 * 			result = emit_temp_var
 * 			emit_conditional_move_instruction(result, block's conditional, true_value, false_value)
 * 			remove the old branch statement
 *
 * 		block_values[block] = result;
 * 		return result
 *
 * else if block has one outgoing edge:
 * 		result = ResolveEdge(block.outgoing_edge)
 *
 *  	block_values[block] = result;
 *  	return result
 *
 * 	else:
 * 		panic for invalid
 */
static three_addr_var_t* resolve_phi_block(basic_block_t* originating_block, phi_resolver_params_t* params){
	/**
	 * Let's first see if this block exists in our set of block values. If it does, then we don't
	 * need to do any more work because we know what value this block resolves to, meaning that we've
	 * already explored this path
	 */
	three_addr_var_t* found_result = hash_set_get(params->block_values, originating_block);
	if(found_result != NULL){
		return found_result;
	}

	/**
	 * If the block is one of our "branching blocks" then we'll need
	 * to convert the branch into an equivalent conditional move statement.
	 * This is done by first recursively exploring both of its edges, and
	 * then packaging both resulting values into a conditional move statement
	 */
	if(dynamic_array_contains(params->branching_blocks, originating_block) != NOT_FOUND){
		/**
		 * Now that we know this is a branching block, we can extract the branch statement
		 * itself and get the conditional movement type while we are at it
		 */
		instruction_t* branch_stmt = originating_block->exit_statement;
		three_addr_var_t* branch_relies_on = branch_stmt->relies_on;
		basic_block_t* if_block = branch_stmt->branch_info.if_block;
		basic_block_t* else_block = branch_stmt->branch_info.else_block;

		/**
		 * Extract the two edges that we need using the utility
		 */
		cfg_edge_t* true_edge = get_edge_for_block(&(originating_block->successors), if_block);
		cfg_edge_t* false_edge = get_edge_for_block(&(originating_block->successors), else_block);

		/**
		 * Let the edge helper derive the true/false result values
		 */
		three_addr_var_t* true_value = resolve_phi_edge(originating_block, true_edge, params);
		three_addr_var_t* false_value = resolve_phi_edge(originating_block, false_edge, params);

		/**
		 * If the true and false paths do not result in the same value, then we will emit a conditional move between them
		 * and insert that into the block
		 */
		three_addr_var_t* result = NULL;
		if(variables_equal(true_value, false_value) == FALSE){
			/**
			 * Emit a dummy result and emit the conditional move expression. This will
			 * rely on the same thing that the branch relies on and will be inserted
			 * directly before the branch
			 */
			result = emit_temp_var(params->result_type);
			conditional_movement_type_t cmove_type = convert_branch_type_to_conditional_movement_type(branch_stmt->branch_info.branch_type);
			instruction_t* conditional_move = emit_conditional_movement_statement(result, true_value, false_value, branch_relies_on, cmove_type, branch_stmt->branch_info.branch_category, branch_stmt->line_number);
			insert_instruction_before_given(conditional_move, branch_stmt);

		/**
		 * Otherwise, they are equal so we don't need a conditional move at all. All that we 
		 * need now is to make the result one of the given variables. This will effectively
		 * remove an entire branch, making the final cmove chain shorter in terms of decisions
		 * than the original if-else-if 
		 */
		} else {
			result = true_value;
		}

		/**
		 * Now that this is in, the branch is no longer needed at all. We will delete this statement and *ALL*
		 * of the successors that we have for this block.
		 *
		 * NOTE: When deleting successors, we need to delete using pre-grabbed block pointers. Deleting
		 * successors alters the underlying successor array, and as such can break references
		 */
		delete_statement(branch_stmt);
		delete_successor(originating_block, if_block);
		delete_successor(originating_block, else_block);

		/**
		 * In order to maintain cohesion, we need to correctly chain these converted
		 * branching blocks back together into a big chain of jump statements. To do
		 * this, we maintain two references:
		 * 	1.) The last visited branch points to the branch immediately prior that we've
		 * 		converted. It is updated every iteration. At the end, the last visited
		 * 		block will be chained to the exit block
		 * 	2.) The first visited branch points to the very first branch we ended up
		 * 		converting. When this algorithm returns, we'll need to chain the old
		 * 		entry block into the first visited branch
		 *
		 * Maintaining these both allows us to build the block chain as we go down
		 * recursively and keep the order correct
		 */
		if(*(params->last_visited_branch) != NULL){
			emit_jump(*(params->last_visited_branch), originating_block);
		} else {
			*(params->first_visited_branch) = originating_block;
		}

		/**
		 * No matter what happened this is the last branch that we visited
		 */
		*(params->last_visited_branch) = originating_block;

		/**
		 * We now need to memoize the result that we just got from exploring this
		 * block by putting it into the hash set. This will ensure that future explorations
		 * do not need to retraverse what we've already found
		 */
		hash_set_insert(params->block_values, originating_block, result);
		return result;

	/**
	 * Otherwise, it is our expectation that this block will end in an
	 * unconditional jump. If it does, then this is going to be one of the so called 
	 * block values and we'll need to resolve this edge as such
	 */
	} else if(does_block_end_in_unconditional_jump(originating_block) == TRUE) {
		/**
		 * There should only be one lone edge to grab here, so we'll get that
		 * and let the ResolveEdge helper take it from there
		 */
		cfg_edge_t* lone_edge = get_edge_at_index(&(originating_block->successors), 0);
		three_addr_var_t* result = resolve_phi_edge(originating_block, lone_edge, params);

		/**
		 * We now need to memoize the result that we just got from exploring this
		 * block by putting it into the hash set. This will ensure that future explorations
		 * do not need to retraverse what we've already found
		 */
		hash_set_insert(params->block_values, originating_block, result);
		return result;

	/**
	 * If we make it here then something is not right. The block should either be branching
	 * or have one outgoing edge at this point. Panic here to stop further work
	 */
	} else {
		trigger_ice_panic("Invalid phi block detected in conditional move conversion traversal");
		return NULL;
	}
}


/**
 * The resolve phi edge helper is invoked when we need to resolve a single outgoing edge from the originating
 * block. When done, this helper will return the three address variable that this edge resolves to. We rely
 * on the memoization that the resolve_phi_block does to prevent us from reexploring previously explored paths
 *
 * Algorithm ResolveEdge:
 * 	if edge.block == exit:
 * 		return block_values[edge's originating block]
 *
 *  return ResolveBlock(edge.block);
 */
static three_addr_var_t* resolve_phi_edge(basic_block_t* originating_block, cfg_edge_t* edge, phi_resolver_params_t* params){
	/**
	 * If this edge goes to the exit block, then we are at the end of the road. We will return
	 * the edge value(three address variable) that this edge's originating block resolves to
	 */
	if(edge->block == params->region_exit_block){
		return hash_set_get(params->block_values, originating_block);
	}

	/**
	 * Otherwise, we need to iteratively explore the destination block that this
	 * edge points to using the resolve_phi_block helper
	 */
	return resolve_phi_block(edge->block, params);
}


/**
 * We are going to have parameter assignment blocks like this:
 * .L6:
 *     result_4 <- t7
 *     jmp .L5
 *
 * We need to extract the assignment that matches the assignee. This will also act as one
 * last line of defense and panic should anything in here not line up. 
 *
 * In the event that we have a constant assignment, we will forc the constant assignment into
 * a regular assignment expression
 */
static inline three_addr_var_t* get_variable_result_from_block(basic_block_t* entry, basic_block_t* block, three_addr_var_t* assignee){
	/**
	 * Should always be the leader statement
	 */
	instruction_t* assignment_expression = block->leader_statement;

	/**
	 * Obvious fail case if we can't find it
	 */
	if(assignment_expression == NULL){
		trigger_ice_panic("Invalid phi assignment block detected\n");
	}

	/**
	 * Another check - this should always be the case
	 */
	if(variables_equal(assignment_expression->operands.oir.assignee, assignee) == FALSE){
		trigger_ice_panic("Phi assignment block does not assign variable");
	}

	/**
	 * We already have an assignment - so nothing to worry about here. We'll
	 * just give back what is being assigned
	 */
	if(assignment_expression->statement_type == THREE_ADDR_CODE_ASSN_STMT){
		return assignment_expression->operands.oir.operand1;

	/**
	 * Otherwise, we have a constant assignment, so we'll need to fix this by
	 * forcing it into an assn stmt through the use of the entry block
	 */
	} else if(assignment_expression->statement_type == THREE_ADDR_CODE_ASSN_CONST_STMT){
		/**
		 * Extract the assigned constant and the given variable type
		 */
		three_addr_const_t* assigned_constant = assignment_expression->operands.oir.constant_operand;
		generic_type_t* result_type = assignment_expression->operands.oir.assignee->type;

		/**
		 * Emit a new constant assignment and throw it into the entry block
		 */
		instruction_t* top_level_const_assignment = emit_assignment_with_const_instruction(emit_temp_var(result_type), assigned_constant, 0); 
		insert_instruction_as_leader(top_level_const_assignment, entry);

		/**
		 * Now rewrite this statement as a constant assignment
		 */
		assignment_expression->statement_type = THREE_ADDR_CODE_ASSN_STMT;
		assignment_expression->operands.oir.operand1 = top_level_const_assignment->operands.oir.assignee;
		assignment_expression->operands.oir.constant_operand = NULL;
		return assignment_expression->operands.oir.operand1;

	/**
	 * Otherwise something went wrong here and we need to fail out
	 */
	} else {
		trigger_ice_panic("Phi assignment block did not have an assignment statement");
		return NULL;
	}
}


/**
 * Split apart a given basic block at the branch, retaining everything that the
 * branch may need. In reality this looks like just retaining the "relies-on" field.
 * We will *NOT* chain the old branch and the newly created one together, that is
 * the responsibility of the caller later on
 *
 * See the example below as to what we're trying to do:
 *
 * .L3:
 * 	t2 <- 5
 * 	t3 <- 4
 * 	t5 <- x_1 < 0
 * 	branch_ge .L7 else .L8
 *
 * Will turn into:
 * 	.L3:
 * 	  t2 <- 5
 * 	  t3 <- 4
 *  -- NO JUMP ADDED FOR NOW ---
 *
 *  .L4:
 *    t5 <- x_1 < 0
 *    branch_ge .L7 else .L8
 */
static inline basic_block_t* split_block_at_branch(basic_block_t* branch_block){
	/**
	 * Allocate a brand new branching block from here. This block will have the
	 * old block's branch moved over to it
	 */
	basic_block_t* new_branching_block = basic_block_alloc(branch_block->function_defined_in, NULL, FALSE);
	new_branching_block->estimated_execution_frequency = branch_block->estimated_execution_frequency;

	/**
	 * First thing that we'll do is move the branch itself over to the new block. 
	 *
	 * NOTE: we need to get the cursor now, before we start deleting and
	 * reorienting stuff
	 */
	instruction_t* branch_stmt = branch_block->exit_statement;
	instruction_t* cursor = branch_stmt->previous_statement;
	delete_statement(branch_stmt);
	add_statement(new_branching_block, branch_stmt);

	/**
	 * Successor management - the if and else block are *NO LONGER*
	 * successors of the old branching block, but are successors
	 * of the new branching block
	 */
	basic_block_t* if_block = branch_stmt->branch_info.if_block;
	basic_block_t* else_block = branch_stmt->branch_info.else_block;
	delete_successor(branch_block, if_block);
	delete_successor(branch_block, else_block);
	add_successor(new_branching_block, if_block, EDGE_TYPE_REAL);
	add_successor(new_branching_block, else_block, EDGE_TYPE_REAL);

	/**
	 * Now we will continue to crawl back until we find an instruction
	 * that sets branch eligible flags. That is the last thing that
	 * we will transplant over
	 */
	while(cursor != NULL){
		/**
		 * Get a temp and then bump the cursor up
		 */
		instruction_t* temp = cursor;
		cursor = cursor->previous_statement;

		/**
		 * Then put this over at the very front of the branching block
		 */
		delete_statement(temp);
		insert_instruction_as_leader(temp, new_branching_block);

		/**
		 * If we have just copied over the value that sets branch eligible flags,
		 * then we've found the branching statement and we are done, so we can
		 * leave out of the loop
		 */
		if(does_OIR_statement_set_branch_eligible_flags(temp) == TRUE){
			break;
		}
	}

	/**
	 * Give back the new branching block. The original mutated block should
	 * already be retained by the caler
	 */
	return new_branching_block;
}


/**
 * Convert the given phi function, with its entry and exit statement and set of branching
 * blocks that we have compiled previously into a set of conditional move statements. Note
 * that running this phi converter will make all dominance relations in the function invalid,
 * and they should be immediately recomputed after this
 *
 * Algorithm convert_phi:
 * 	block_values = hashset()
 * 	instructions = dynamic_array();
 *
 * 	for parameter in phi parameters:
 * 		block_values[parameter.block] = parameter.variable's assignee
 *
 * 	result = ResolveBlock(entry)
 *
 * 	return result;
 */
static void convert_phi(instruction_t* phi_statement, basic_block_t* entry, basic_block_t* exit, dynamic_array_t* branching_blocks){
	/**
	 * Give us adequate room in the keyspace for our phi parameters
	 */
	int32_t keyspace = phi_statement->parameters.phi_parameters.current_index * 10;
	hash_set_t block_values = hash_set_alloc(hash_pointer_FNV_1a64, keyspace);
	generic_type_t* assignee_type = phi_statement->operands.oir.assignee->type;

	/**
	 * We will need to split the entry block at its branch in order to avoid issues with control
	 * resolution. We will split the new block at the branch statement itself, so that we are
	 * able to safely reorder things. This will return a new block with the first branch itself
	 * inside of it. Once done, this "new entry branch" will contain branch info only, leaving
	 * our actual entry block free to just have setup info
	 */
	basic_block_t* new_entry_branch = split_block_at_branch(entry);

	/**
	 * Now that we've split the block, we'll need to replace the
	 * pointer to the original entry block with one to the
	 * new entry branch
	 */
	for(int32_t i = 0; i < branching_blocks->current_index; i++){
		if(branching_blocks->internal_array[i] == entry){
			branching_blocks->internal_array[i] = new_entry_branch;
			break;
		}
	}

	/**
	 * Insert all of the phi parameters into the edge-values hashset. This maps the parameter's
	 * block to the variable that comes from the block, according to the phi function
	 */
	for(int32_t i = 0; i < phi_statement->parameters.phi_parameters.current_index; i++){
		phi_parameter_t* parameter = get_phi_parameter_at_index(&(phi_statement->parameters.phi_parameters), i);

		/**
		 * Get the variable that is assigned to this given phi parameter. If this assignment is a const assignment,
		 * we will force it to be a variable assignment in the helper
		 *
		 * We need to map the originating block(parameter block) to the parameter result
		 */
		three_addr_var_t* parameter_result = get_variable_result_from_block(entry, parameter->block, parameter->variable);
		hash_set_insert(&block_values, parameter->block, parameter_result);
	}

	/**
	 * Now that we've done all of the setup, we can invoke the resolver using the
	 * recursive traversal helper. We'll first package up the parameters that are
	 * needed in here
	 */
	basic_block_t* first_visited_branch = NULL;
	basic_block_t* last_visited_branch = NULL;
	phi_resolver_params_t params = {
									assignee_type,
									&block_values,
									branching_blocks,
									exit,
									&first_visited_branch,
									&last_visited_branch
								   };

	three_addr_var_t* final_assignee = resolve_phi_block(new_entry_branch, &params);

	/**
	 * Final linkage - jump from the entry to the branch that we first visited and from the branch
	 * that we last visited to the exit block
	 */
	emit_jump(entry, first_visited_branch);
	emit_jump(last_visited_branch, exit);

	/**
	 * To tie everything in we'll emit an assignment instruction using the phi assignee and the final resolved variable, and then
	 * we'll scrap the old phi statement entirely
	 */
	instruction_t* assignment_instruction = emit_assignment_instruction(phi_statement->operands.oir.assignee, emit_var_copy(final_assignee), phi_statement->line_number);
	insert_instruction_before_given(assignment_instruction, phi_statement);
	delete_statement(phi_statement);

	/**
	 * Once we're done we can deallocate the block to value hash set
	 */
	hash_set_dealloc(&block_values);
}


/**
 * If we have examples like below, we can optimize into converting moves where we avoid the jumping
 * altogether in favor of this kind of conditional assignment. This is a common pattern that we'll
 * have people do so it is worth it to optimize into a conditional assignment. 
 *
 * Here is an example of what we are looking to do:
 *
 * .L3:
 * 	t5 <- x_0 > y_0
 * 	branch_le .L4 else .L5
 *
 * .L5:
 * 	z_0 <- x_0 
 * 	jmp .L6
 *
 * .L4:
 * 	z_1 <- y_0 
 * 	jmp .L6
 *
 * .L6:
 * 	 z_2 <- phi(z_0, z_1)
 * 	 ...
 * 	 ...
 *
 * We would be able to convert this into:
 * 	t5 <- x_0 > y_0
 * 	z_2 <- cmove_le y_0 else x_0
 *
 * This function returns true if we were able to optimize and false if we were not
 */
static u_int8_t convert_phi_into_conditional_move_if_possible(instruction_t* phi_function){
	/**
	 * Extract the block, phi parameters, and type that we'll need to do this
	 */
	basic_block_t* phi_block = phi_function->block_contained_in;
	phi_parameter_array_t* phi_parameters = &(phi_function->parameters.phi_parameters);
	generic_type_t* phi_type = phi_function->operands.oir.assignee->type;

	/**
	 * Some types(like floats) are not compatible for conditional moves
	 * at all. If we see something like this then there is nothing more
	 * that we can do
	 */
	if(is_type_conditional_move_compatible(phi_type) == FALSE){
		return FALSE;
	}

	/**
	 * Anything more than 4 and this becomes generally unprofitable. We are essentially creating
	 * a giant chain of instructions. If we have a giant conditional move chain all in one
	 * block, the register pressure for that will be quite high(remember that we have to
	 * keep the unconditionally moved else value alive)
	 */
	if(phi_parameters->current_index > MAX_IF_TO_CMOV_CONDITIONALS){
		return FALSE;
	}

	/**
	 * The top level block is whatever dominates this phi block. Remember that domination
	 * in this context means that all paths that hit the phi block must first pass through
	 * the dominator. We are using the immediate dominator because it is the closest
	 * block that dominates. In the example above, .L3 dominates .L6. If this top
	 * level block ends up being a switch statement, we cannot proceed
	 */
	basic_block_t* top_level_block = phi_block->dominator_info.immediate_dominator;

	/**
	 * Before going on, we must also verify that the "merge" block(the phi function's block)
	 * *postdominates* the top level block. If it does not, then we have some other exit from
	 * the if-else-if chain that we can't optimize and we'll have to leave
	 */
	if(does_block_postdominate_given(phi_block, top_level_block) == FALSE){
		return FALSE;
	}

	/**
	 * Now that we know the entry and exit are valid, we will traverse everywhere from exit
	 * to entry and validate all blocks inbetween. Along our traversal, we will also be validating
	 * the branching and non-branching blocks to ensure that they are safe to optimize. If this
	 * helper returns FALSE it means that we found something that prohibits us from doing this optimization,
	 * so we will leave
	 */
	dynamic_array_t branching_blocks = dynamic_array_alloc();
	if(traverse_and_validate_region_blocks(phi_function, &branching_blocks) == FALSE){
		dynamic_array_dealloc(&branching_blocks);
		return FALSE;
	}

	/**
	 * The helper will now convert the entire phi function into a sequence of conditional
	 * moves now that we know this works
	 */
	convert_phi(phi_function, top_level_block, phi_block, &branching_blocks);
	return TRUE;
}


/**
 * Spin through the entire function and attempt to convert phi fucntions into conditional moves. This
 * has the end goal of reducing the overall amount of branching. Note that this is only possible
 * in simplified cases, where the blocks preceeding the phi are empty
 *
 * This function returns true if we were able to optimize at least one branching assignment and false if we
 * were not
 */
static u_int8_t optimize_branching_assignments_where_possible(dynamic_array_t* current_function_blocks, basic_block_t* function_entry, basic_block_t* function_exit){
	/**
	 * By default assume that we were unable to optimize a branching assignment. We'll
	 * also need a tracker to see if we were able to optimize one in the loop
	 */
	u_int8_t optimized_branching_assignment = FALSE;
	u_int8_t optimized_in_iteration = FALSE;

	/**
	 * This while loop represents everything that we need to do while optimizing branching
	 * assignments, including all needed recomputations
	 */
	do {
		/**
		 * Reset this for each iteration - default assumption is that we've found nothing
		 */
		optimized_in_iteration = FALSE;

		/**
		 * Run through all of these function blocks
		 */
		for(int32_t i = 0; i < current_function_blocks->current_index; i++){
			basic_block_t* candidate = dynamic_array_get_at(current_function_blocks, i);

			/**
			 * Run through all of the statements so long as we are seeing phi statements
			 */
			instruction_t* cursor = candidate->leader_statement;
			while(cursor != NULL && cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
				/**
				 * If we are able to convert at least one phi, we will immediately exit
				 * both loops and perform a recomputation of everything. Otherwise we
				 * just keep going
				 */
				if(convert_phi_into_conditional_move_if_possible(cursor) == TRUE){
					optimized_branching_assignment |= TRUE;
					optimized_in_iteration = TRUE;
					goto loop_exit;
				}

				cursor = cursor->next_statement;
			}
		}

	loop_exit:
		/**
		 * Only do all of this computation if we did end up simplifying something
		 */
		if(optimized_in_iteration == TRUE){
			/**
			 * Before going forward, we'll need to update the control flow relations for this given function. We rely
			 * on dominator information for a lot of our decisions, so a fresh set of these is necessary
			 */
			recompute_all_control_flow_relations_for_function(current_function_blocks, function_entry, function_exit);

			/**
			 * Doing this inavoidably screws the ordering up for everything in the function. As such, we'll
			 * need to reorder the entire thing once we get here
			 */
			order_function_blocks(current_function_blocks, function_entry);

			/**
			 * Doing this relies on use counts for us. As such, we'll repopulate the use counts every
			 * time we try to optimize this
			 */
			populate_use_counts_for_function(current_function_blocks);

			/**
			 * Run the mark and sweep pass first. This will also take care of all control flow relations
			 * that need to be recalculated
			 */
			perform_mark_and_sweep_pass(current_function_blocks, function_entry, function_exit);

			/**
			 * Following that we will run a branch reduction pass. This will allow us to compress
			 * the blocks that end in jumps into one big block
			 */
			if(perform_branch_reduction_pass(current_function_blocks, function_entry, function_exit) == SIMPLIFICATION_INSTRUCTIONS_AND_CONTROL_FLOW){
				order_function_blocks(current_function_blocks, function_entry);
			}

			/**
			 * Following that, we will run the simplifier one more time just to clean up
			 * anything that has been exposed by this optimizaiton
			 */
			run_simplifier(current_function_blocks, function_entry);
		}

	/**
	 * If we optimized at least once this 
	 */
	} while(optimized_in_iteration == TRUE);

	/**
	 * This flag will be true if we optimized at least one branching assignment
	 */
	return optimized_branching_assignment;
}


/**
 * Emit a constant copy if and only if this is not a NULL pointer
 */
static inline three_addr_const_t* emit_constant_copy_if_not_null(three_addr_const_t* constant){
	return constant != NULL ? emit_constant_copy(constant) : NULL;
}


/**
 * Create a new addressing operands struct based on the original one that was given to us
 *
 * NOTE: we will also create a straight duplicate of the constant so that we avoid any collisions
 * in the future. Constant values are expected to be mutated
 */
static addressing_operands_t generate_OIR_addressing_operands_with_additional_offset(addressing_operands_t* original_operands, int64_t offset){
	//Get a direct copy of these operands
	addressing_operands_t new_operands = *original_operands;

	//We need to clone this always to avoid different calls stepping over eachother
	new_operands.address_offset = emit_constant_copy_if_not_null(new_operands.address_offset);

	switch(new_operands.addressing_mode){
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY: {
			new_operands.address_offset = emit_direct_integer_or_char_constant(offset, i64);
			new_operands.addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;
			break;
		}

		case ADDRESSING_MODE_REGISTERS_ONLY: {
			new_operands.address_offset = emit_direct_integer_or_char_constant(offset, i64);
			new_operands.addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;
			break;
		}

		case ADDRESSING_MODE_RIP_RELATIVE: {
			new_operands.address_offset = emit_direct_integer_or_char_constant(offset, i64);
			new_operands.addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;
			break;
		}

		case ADDRESSING_MODE_INDEX_AND_SCALE: {
			new_operands.address_offset = emit_direct_integer_or_char_constant(offset, i64);
			new_operands.addressing_mode = ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE;
			break;
		}

		case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
			new_operands.address_offset = emit_direct_integer_or_char_constant(offset, i64);
			new_operands.addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE;
			break;
		}

		/**
		 * These all already have offsets, so we won't need to change the type at all,
		 * we just need to sum the additional offset with it
		 */
		case ADDRESSING_MODE_OFFSET_ONLY:
		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
			sum_constant_with_raw_int64_value(new_operands.address_offset, i64, offset);
			break;
		}

		default: {
			trigger_ice_panic("Invalid addressing mode detected");
			break;
		}
	}

	return new_operands;
}


/**
 * Generate an OIR load statement from the given addressing operands, with the result being stored in the given assignee
 */
static instruction_t* generate_OIR_load_from_addressing_operands(addressing_operands_t* address_operands, three_addr_var_t* assignee,
																 generic_type_t* memory_write_type){
	instruction_t* load_instruction = calloc(1, sizeof(instruction_t));

	//Populate the access type, write type and copy all of the operands over
	load_instruction->memory_access_type = READ_FROM_MEMORY;
	load_instruction->statement_type = THREE_ADDR_CODE_LOAD_STATEMENT;
	load_instruction->type_storage.memory_read_write_type = memory_write_type;
	load_instruction->operands.oir.source_address_expression = *address_operands;

	/**
	 * One special caveat - we always want to have a completely distinct address offset from the
	 * original constant operands. It is expected that this address offset can be changed, so every
	 * addressing operation must have a unique one
	 */
	load_instruction->operands.oir.source_address_expression.address_offset = emit_constant_copy_if_not_null(address_operands->address_offset);

	//Store the assignee
	load_instruction->operands.oir.assignee = assignee;
	return load_instruction;
}


/**
 * Generate an OIR lea statement from the given addressing operands, with the assignee being the given assignee
 */
static instruction_t* generate_OIR_lea_from_addressing_operands(addressing_operands_t* address_operands, three_addr_var_t* assignee){
	instruction_t* lea_instruction = calloc(1, sizeof(instruction_t));

	//Populate the access type, write type and copy all of the operands over
	lea_instruction->statement_type = THREE_ADDR_CODE_LEA_STMT;
	lea_instruction->memory_access_type = NO_MEMORY_ACCESS;
	lea_instruction->operands.oir.source_address_expression = *address_operands;

	/**
	 * One special caveat - we always want to have a completely distinct address offset from the
	 * original constant operands. It is expected that this address offset can be changed, so every
	 * addressing operation must have a unique one
	 */
	lea_instruction->operands.oir.source_address_expression.address_offset = emit_constant_copy_if_not_null(address_operands->address_offset);

	//Store the assignee
	lea_instruction->operands.oir.assignee = assignee;
	return lea_instruction;
}


/**
 * Generate an OIR store statement for the given address operands, that stores the given result variable
 * with the given memory write type
 */
static instruction_t* generate_OIR_store_variable_from_address_operands(addressing_operands_t* address_operands, three_addr_var_t* result_to_store,
																		generic_type_t* memory_write_type){
	instruction_t* store_instruction = calloc(1, sizeof(instruction_t));

	//Populate the access type, write type and copy all of the operands over
	store_instruction->memory_access_type = WRITE_TO_MEMORY;
	store_instruction->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	store_instruction->type_storage.memory_read_write_type = memory_write_type;
	store_instruction->operands.oir.destination_address_expression = *address_operands;

	/**
	 * One special caveat - we always want to have a completely distinct address offset from the
	 * original constant operands. It is expected that this address offset can be changed, so every
	 * addressing operation must have a unique one
	 */
	store_instruction->operands.oir.destination_address_expression.address_offset = emit_constant_copy_if_not_null(address_operands->address_offset);

	//Storing variable goes in operand1
	store_instruction->operands.oir.operand1 = result_to_store;
	return store_instruction;
}


/**
 * Generate an OIR store statement for the given address operands, that stores the given result variable
 * with the given memory write type
 */
static instruction_t* generate_OIR_store_constant_from_address_operands(addressing_operands_t* address_operands, three_addr_const_t* result_to_store,
																		generic_type_t* memory_write_type){
	instruction_t* store_instruction = calloc(1, sizeof(instruction_t));

	//Populate the access type, write type and copy all of the operands over
	store_instruction->memory_access_type = WRITE_TO_MEMORY;
	store_instruction->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	store_instruction->type_storage.memory_read_write_type = memory_write_type;
	store_instruction->operands.oir.destination_address_expression = *address_operands;

	/**
	 * One special caveat - we always want to have a completely distinct address offset from the
	 * original constant operands. It is expected that this address offset can be changed, so every
	 * addressing operation must have a unique one
	 */
	store_instruction->operands.oir.destination_address_expression.address_offset = emit_constant_copy_if_not_null(address_operands->address_offset);

	//Put the storing constant in the constant operand
	store_instruction->operands.oir.constant_operand = result_to_store;
	return store_instruction;
}


/**
 * Generate an OIR memory copy statement from the given address operands 
 */
static instruction_t* generate_OIR_memory_copy_from_address_operands(addressing_operands_t* destination_address, addressing_operands_t* source_address,
																		generic_type_t* memory_write_type){
	instruction_t* store_instruction = calloc(1, sizeof(instruction_t));

	//Populate the access type, write type and copy all of the operands over
	store_instruction->memory_access_type = WRITE_TO_MEMORY;
	store_instruction->statement_type = THREE_ADDR_CODE_MEMORY_COPY_STATEMENT;
	store_instruction->type_storage.memory_read_write_type = memory_write_type;
	store_instruction->optional_storage.byte_amount_to_copy = memory_write_type->type_size;

	//Copy the source and destination addressing expressions over
	store_instruction->operands.oir.destination_address_expression = *destination_address;
	store_instruction->operands.oir.source_address_expression = * source_address;

	/**
	 * One special caveat - we always want to have a completely distinct address offset from the
	 * original constant operands. It is expected that this address offset can be changed, so every
	 * addressing operation must have a unique one
	 */
	store_instruction->operands.oir.destination_address_expression.address_offset = emit_constant_copy_if_not_null(destination_address->address_offset);
	store_instruction->operands.oir.source_address_expression.address_offset = emit_constant_copy_if_not_null(source_address->address_offset);

	return store_instruction;
}


/**
 * Go through all of the members of the given struct initializer and create the equivalent OIR store statement
 * for each member along the way. In the event that a recursive initializer is hit, we will package up a fresh
 * addressing_operands_t struct and invoke that
 */
static void convert_struct_initializer_into_OIR_stores(addressing_operands_t* base_address, three_addr_initializer_t* struct_initializer, instruction_t* original_instruction){
	//Extract the struct type
	generic_type_t* struct_type = struct_initializer->type;

	//Maintain a current offset for us to go through
	int32_t current_offset = 0;

	/**
	 * Run through all of the results and dispatch accordingly based on what
	 * the given result actually is
	 */
	for(int32_t i = 0; i < struct_initializer->results.results_current_index; i++){
		/**
		 * We'll need the initializer and the struct member itself here
		 */
		initializer_result_t* result = get_intializer_result_at_index(struct_initializer, i);
		symtab_variable_record_t* struct_record = get_struct_member_at_index(struct_type, i);

		//The current offset will always just be this struct offset
		current_offset = struct_record->struct_offset;

		/**
		 * First we'll generate all of our new operands using the current base address and the new offset
		 */
		addressing_operands_t new_operands = generate_OIR_addressing_operands_with_additional_offset(base_address, current_offset);

		switch(result->result_type){
			/**
			 * For a variable we could be doing a regular store or a memory copy. The type of
			 * the struct record will determine this
			 */
			case INITIALIZER_RESULT_TYPE_VARIABLE: {
				if(is_type_assigned_by_copy(struct_record->type_defined_as) == FALSE){
					instruction_t* result_storage = generate_OIR_store_variable_from_address_operands(&new_operands, result->value.variable_value, struct_record->type_defined_as);
					insert_instruction_before_given(result_storage, original_instruction);
				} else {
					addressing_operands_t source_address = {result->value.variable_value, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};
					instruction_t* result_storage = generate_OIR_memory_copy_from_address_operands(&new_operands, &(source_address), struct_record->type_defined_as);
					insert_instruction_before_given(result_storage, original_instruction);
				}

				break;
		    }

			case INITIALIZER_RESULT_TYPE_CONSTANT:{
				instruction_t* result_storage = generate_OIR_store_constant_from_address_operands(&new_operands, result->value.constant_value, struct_record->type_defined_as);
				insert_instruction_before_given(result_storage, original_instruction);
				break;
		 	}

			/**
			 * For a sub-initializer we will need to recursively invoke the initializer
			 * rule. Before doing that, we will need to create a new operands struct and
			 * create a new offset that accounts for the current offset
			 */
			case INITIALIZER_RESULT_TYPE_SUB_INITIALIZER: {
				/**
				 * Now that we've packaged up the new operands, we can recursively call
				 * the appropriate emitter based on the initializer result
				 */
				three_addr_initializer_t* initializer = result->value.initializer_value;
				switch(initializer->initializer_type){
					case INITIALIZER_TYPE_ARRAY:
						convert_array_initializer_into_OIR_stores(&new_operands, initializer, original_instruction);
						break;

					case INITIALIZER_TYPE_STRUCT:
						convert_struct_initializer_into_OIR_stores(&new_operands, initializer, original_instruction);
						break;
				}

				break;
			}
		}
	}
}


/**
 * Go through all of the members of the given array initializer and create the equivalent OIR store statement for each one
 * along the way. In the event that a recursive initializer is hit, we will package up a fresh addressing_operands_t 
 * struct and invoke that
 */
static void convert_array_initializer_into_OIR_stores(addressing_operands_t* base_address, three_addr_initializer_t* array_initializer, instruction_t* original_instruction){
	/**
	 * The array type and member type should always be stored inside of this
	 * given initializer so we can extract that now
	 */
	generic_type_t* array_type = array_initializer->type;
	generic_type_t* member_type = array_type->internal_types.member_type;
	int32_t member_type_size = member_type->type_size;

	//Maintain the current offset from our perspective inside of this initializer
	int32_t current_array_offset = 0;

	/**
	 * Crawl the initializer's members and dispatch to the appropriate rule
	 * based on each member type. Even though arrays are homogenous in Ollie types,
	 * the initializer could have a mismatch of variables and constants
	 */
	for(int32_t i = 0; i < array_initializer->results.results_current_index; i++){
		/**
		 * Extract the result and generate a new set of addressing operands with this
		 * new offset
		 */
		initializer_result_t* result = get_intializer_result_at_index(array_initializer, i);
		addressing_operands_t new_operands = generate_OIR_addressing_operands_with_additional_offset(base_address, current_array_offset);

		switch(result->result_type){
			/**
			 * We may be doing a memory copy based on the type that we're storing, or a generic store. Split
			 * based on the member type and emit appropriately
			 */
			case INITIALIZER_RESULT_TYPE_VARIABLE: {
				if(is_type_assigned_by_copy(member_type) == FALSE){
					instruction_t* result_storage = generate_OIR_store_variable_from_address_operands(&new_operands, result->value.variable_value, member_type);
					insert_instruction_before_given(result_storage, original_instruction);
				} else {
					addressing_operands_t source_address = {result->value.variable_value, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};
					instruction_t* result_storage = generate_OIR_memory_copy_from_address_operands(&new_operands, &source_address, member_type);
					insert_instruction_before_given(result_storage, original_instruction);
				}

				break;
		    }

			/**
			 * For constant storage just emit the store constant instruction and insert before given
			 */
			case INITIALIZER_RESULT_TYPE_CONSTANT: {
				instruction_t* result_storage = generate_OIR_store_constant_from_address_operands(&new_operands, result->value.constant_value, member_type);
				insert_instruction_before_given(result_storage, original_instruction);
				break;
			}

			/**
			 * For a sub-initializer we will need to recursively invoke the initializer
			 * rule. Before doing that, we will need to create a new operands struct and
			 * create a new offset that accounts for the current offset
			 */
			case INITIALIZER_RESULT_TYPE_SUB_INITIALIZER: {

				/**
				 * Now that we've packaged up the new operands, we can recursively call
				 * the appropriate emitter based on the initializer result
				 */
				three_addr_initializer_t* initializer = result->value.initializer_value;
				switch(initializer->initializer_type){
					case INITIALIZER_TYPE_ARRAY:
						convert_array_initializer_into_OIR_stores(&new_operands, initializer, original_instruction);
						break;

					case INITIALIZER_TYPE_STRUCT:
						convert_struct_initializer_into_OIR_stores(&new_operands, initializer, original_instruction);
						break;
				}

				break;
			}
		}

		/**
		 * The current offset is always updated by adding one more member
		 * type size to it for each element that we process. This is done
		 * after the fact because we're preparing for the next element. Unlike
		 * with structs, array members are homogenous so this is always the
		 * same
		 */
		current_array_offset += member_type_size;
	}
}


/**
 * Convert an initializer statement into OIR store statements. This represents the final
 * lowering step for intializers before we end up converting it all into x86 assembly. This
 * step will generate a lot of instructions as each individual member needs at least one store,
 * with recursive initializers needing more. We will rebuild the window from the very first
 * statement once we are done with this, and the original instruction will be deleted
 *
 * NOTE: this function will return the final created statement to the caller
 */
static instruction_t* convert_initializer_statement_into_OIR_store_statements(instruction_t* initializer_statement){
	//Grab a pointer to the base address to make this work
	addressing_operands_t* base_address = &(initializer_statement->operands.oir.destination_address_expression);

	//Extract the initializer and call out to the appropriate rule
	three_addr_initializer_t* initializer = initializer_statement->operands.oir.initializer_operand;
	switch(initializer->initializer_type){
		case INITIALIZER_TYPE_ARRAY:
			convert_array_initializer_into_OIR_stores(base_address, initializer, initializer_statement);
			break;

		case INITIALIZER_TYPE_STRUCT:
			convert_struct_initializer_into_OIR_stores(base_address, initializer, initializer_statement);
			break;
	}

	/**
	 * Once we've reached the end, the original statement is useless. As the return
	 * value of the function we will give back the very last store statement that we
	 * create, which will be the statement immediately before the old initializer
	 */
	instruction_t* last_store_statement = initializer_statement->previous_statement;
	delete_statement(initializer_statement);
	return last_store_statement;
}


/**
 * Crawl over the entire function, lowering any initializers that we see into equivalent store statement
 * chains in OIR. This represents the final lowering step for initializers and will leave the entire function
 * ready for instruction selection. This function returns TRUE if we found at least one initializer which
 * will tell the caller that it needs to trigger additional simplification
 */
static inline u_int8_t lower_all_initializer_statements(dynamic_array_t* function_blocks){
	//By default assume we found no initializers
	u_int8_t found_initializer = FALSE;

	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block_to_process = dynamic_array_get_at(function_blocks, i);

		//Run through every statement and perform the lowering
		instruction_t* instruction_cursor = block_to_process->leader_statement;
		while(instruction_cursor != NULL){
			/**
			 * If we see an initializer call out to the helper. Remember that the
			 * helper returns a pointer to the last statement created, so we'll need 
			 * to reassign the cursor to that
			 */
			if(instruction_cursor->statement_type == THREE_ADDR_CODE_INITIALIZER_STMT) {
				//Flag that we did find an initializer
				found_initializer = TRUE;

				instruction_cursor = convert_initializer_statement_into_OIR_store_statements(instruction_cursor);
			}

			instruction_cursor = instruction_cursor->next_statement;
		}
	}

	return found_initializer;
}


/*
 * Emit a 16 byte load/store copy instruction pair. This instruction will be using the specialized
 * movdqu instruction when it eventually gets selected later on down the road and will use the specialied
 * F128 basic type to represent the 16 byte copy
 *
 * Both source and destination will always be given to us as addressing mode expressions
 *
 * This helper will return a copy pair struct that contains the load and store instructions
 */
static inline instruction_copy_pair_t emit_16_byte_copy_pair(addressing_operands_t* source_memory_address, addressing_operands_t* dest_memory_address, u_int64_t current_offset){
	//Double quad word storage variable here
	three_addr_var_t* temporary_storage_variable = emit_temp_var(double_quad_word);

	/**
	 * Generate the source operands with the additional offset and create an OIR load from them
	 */
	addressing_operands_t source_operands = generate_OIR_addressing_operands_with_additional_offset(source_memory_address, current_offset);
	instruction_t* load_instruction = generate_OIR_load_from_addressing_operands(&source_operands, temporary_storage_variable, double_quad_word);

	/**
	 * Then generate the destination operands with the additional offset, then repackage them into an OIR store
	 */
	addressing_operands_t destination_operands = generate_OIR_addressing_operands_with_additional_offset(dest_memory_address, current_offset);
	instruction_t* store_instruction = generate_OIR_store_variable_from_address_operands(&destination_operands, temporary_storage_variable, double_quad_word);

	//Package up and return the copy pair
	return (instruction_copy_pair_t){load_instruction, store_instruction};
}


/*
 * Emit an 8 byte load/store copy instruction pair. This instruction will use a regular movq and an i64 when
 * it gets instruction selected down the road
 *
 * Both source and destination will always be given to us as addressing mode expressions
 *
 * This helper will return a copy pair struct that contains the load and store instructions
 */
static inline instruction_copy_pair_t emit_8_byte_copy_pair(addressing_operands_t* source_memory_address, addressing_operands_t* dest_memory_address, u_int64_t current_offset){
	//Quad word storage variable here
	three_addr_var_t* temporary_storage_variable = emit_temp_var(i64);

	/**
	 * Generate the source operands with the additional offset and create an OIR load from them
	 */
	addressing_operands_t source_operands = generate_OIR_addressing_operands_with_additional_offset(source_memory_address, current_offset);
	instruction_t* load_instruction = generate_OIR_load_from_addressing_operands(&source_operands, temporary_storage_variable, i64);

	/**
	 * Then generate the destination operands with the additional offset, then repackage them into an OIR store
	 */
	addressing_operands_t destination_operands = generate_OIR_addressing_operands_with_additional_offset(dest_memory_address, current_offset);
	instruction_t* store_instruction = generate_OIR_store_variable_from_address_operands(&destination_operands, temporary_storage_variable, i64);

	//Package up and return the copy pair
	return (instruction_copy_pair_t){load_instruction, store_instruction};
}


/**
 * Emit a 4 byte load/store copy instruction pair. This instruction will use a regular movl and an i32 when
 * it gets instruction selected down the road
 *
 * Both source and destination will always be given to us as addressing mode expressions
 *
 * This helper will return a copy pair struct that contains the load and store instructions
 */
static inline instruction_copy_pair_t emit_4_byte_copy_pair(addressing_operands_t* source_memory_address, addressing_operands_t* dest_memory_address, u_int64_t current_offset){
	//Double word storage variable here
	three_addr_var_t* temporary_storage_variable = emit_temp_var(i32);

	/**
	 * Generate the source operands with the additional offset and create an OIR load from them
	 */
	addressing_operands_t source_operands = generate_OIR_addressing_operands_with_additional_offset(source_memory_address, current_offset);
	instruction_t* load_instruction = generate_OIR_load_from_addressing_operands(&source_operands, temporary_storage_variable, i32);

	/**
	 * Then generate the destination operands with the additional offset, then repackage them into an OIR store
	 */
	addressing_operands_t destination_operands = generate_OIR_addressing_operands_with_additional_offset(dest_memory_address, current_offset);
	instruction_t* store_instruction = generate_OIR_store_variable_from_address_operands(&destination_operands, temporary_storage_variable, i32);

	//Package up and return the copy pair
	return (instruction_copy_pair_t){load_instruction, store_instruction};
}


/**
 * Emit a 2 byte load/store copy instruction pair. This instruction will use a regular movw and an i16 when
 * it gets instruction selected down the road
 *
 * Both source and destination will always be given to us as addressing mode expressions
 *
 * This helper will return a copy pair struct that contains the load and store instructions
 */
static inline instruction_copy_pair_t emit_2_byte_copy_pair(addressing_operands_t* source_memory_address, addressing_operands_t* dest_memory_address, u_int64_t current_offset){
	//Word storage variable here
	three_addr_var_t* temporary_storage_variable = emit_temp_var(i16);

	/**
	 * Generate the source operands with the additional offset and create an OIR load from them
	 */
	addressing_operands_t source_operands = generate_OIR_addressing_operands_with_additional_offset(source_memory_address, current_offset);
	instruction_t* load_instruction = generate_OIR_load_from_addressing_operands(&source_operands, temporary_storage_variable, i16);

	/**
	 * Then generate the destination operands with the additional offset, then repackage them into an OIR store
	 */
	addressing_operands_t destination_operands = generate_OIR_addressing_operands_with_additional_offset(dest_memory_address, current_offset);
	instruction_t* store_instruction = generate_OIR_store_variable_from_address_operands(&destination_operands, temporary_storage_variable, i16);

	//Package up and return the copy pair
	return (instruction_copy_pair_t){load_instruction, store_instruction};
}


/**
 * A memory copy instruction that is only one statement inside of OIR will 
 * routinely balloon to 10/20 statements inside of actual assembly. The
 * most that we can copy in a two instruction pair is 16 bytes. We may
 * need to scale that down if we have a fractional part of the struct/union
 * remaining to copy
 *
 * General idea:
 * 	Say we have a struct that occupies 40 bytes of memory. We will need
 * 	to chunk this into 16 + 16 + 8 bytes of copying. Each copy takes
 * 	2 instructions so we will end up producing at least 6 instructions to make
 * 	this happen
 *
 * 	memory copy (MEM<x>) <- (MEM<y>)
 * 	Assume that x and y are 40 byte structs. y starts at stack address 0, x will start at address 48(padding)
 *
 * 	 movdqu (%rsp), %xmm2  	 <--- Load 16 byte chunk #1
 * 	 movaps %xmm2, 48(%rsp)  <--- Store 16 byte chunk #1
 * 	 movdqu 16(%rsp), %xmm2  <--- Load 16 byte chunk #2
 * 	 movaps %xmm2, 64(%rsp)  <--- Store 16 byte chunk #2
 * 	 movq 32(%rsp), %rax  	 <--- Load 8 byte chunk #3
 * 	 movq %rax, 80(%rsp)  <--- Store 8 byte chunk #3
 * 	
 *	Note that we need to to use SSE registers and the special "movdqu"(move unaligned double quadword) to just
 *	go about copying here when we have 16 byte chunks. Anything 8 bytes and below we will just be using
 *	movq/movl/movw etc.
 *
 *	In order to simplify things, we will first be converting these all into load/store operations and will
 *	allow the existing processes to convert from there inside of the instruction selector itself. This ensures
 *	that we maintain all of the existing logic around memory address variables
 *
 * NOTE: this will return a pointer to the last instruction that was emitted by this function
 */
static instruction_t* convert_memory_copy_statement_into_loads_and_stores(instruction_t* memory_copy_statement){
	/**
	 * Since this function performs a copy assignment, we'll need to make sure that everything here 
	 * is going to be aligned so that we can use x86 aligned moves. The initial alignment
	 * flag will tell us that we need to account for the 8 bytes that a call offsets
	 * on the stack frame. We wait to set this flag until we get here in the instruction
	 * simplifier for simplicity, because we know that every memory copy must flow through here
	 */
	basic_block_t* block = memory_copy_statement->block_contained_in;
	block->function_defined_in->requires_initial_alignment = TRUE;

	/**
	 * For memory copy statements we copy from the source memory
	 * address into the destination memory address
	 */
	addressing_operands_t* source_memory_address = &(memory_copy_statement->operands.oir.source_address_expression);
	addressing_operands_t* destination_memory_address = &(memory_copy_statement->operands.oir.destination_address_expression);

	//Maintain the current offset. This is going to be the same for the source and destination
	u_int64_t current_offset = 0;

	/**
	 * Due to unique situations that we may enounter(like pass by copy parameters), we may need
	 * to adjust the memory address that the source has if we're copying after a new stack allocation
	 * statement. We maintain a base adjustment amount just for this purpose. This would be in the
	 * first address operand if it exists. Since the source memory address is a set of addressing operands,
	 * and this adjustment is constant, we can go ahead and bake this into the source address now
	 */
	u_int64_t source_adjustment = source_memory_address->address_operand1->memory_address_base_adjustment;
	*source_memory_address = generate_OIR_addressing_operands_with_additional_offset(source_memory_address, source_adjustment);

	//We always use the dedicated field to determine how many bytes we should be copying
	u_int64_t remaining_copy_amount = memory_copy_statement->optional_storage.byte_amount_to_copy;

	//We need to keep track of the last instruction. This will be constantly updated by every function we call
	instruction_t* last_instruction = memory_copy_statement;

	do {
		instruction_copy_pair_t copy_pair;

		/**
		 * More than 16 bytes remain - we will tackle this using a 16
		 * byte copy
		 */
		if(remaining_copy_amount >= 16) {
			copy_pair = emit_16_byte_copy_pair(source_memory_address, destination_memory_address, current_offset);

			//We copied 16 so we knock down how much we have left
			remaining_copy_amount -= 16;

			//The current offset has now increased by 16
			current_offset += 16;

		/**
		 * More than 8 but less than 16, we will use a regular movq for this
		 */
		} else if(remaining_copy_amount >= 8) {
			copy_pair = emit_8_byte_copy_pair(source_memory_address, destination_memory_address, current_offset);

			//We copied 8 so we knock down how much we have left
			remaining_copy_amount -= 8;

			//The current offset has now increased by 8
			current_offset += 8;

		/**
		 * More than 4 but less than 8, we will use a movl for this
		 */
		} else if(remaining_copy_amount >= 4) {
			copy_pair = emit_4_byte_copy_pair(source_memory_address, destination_memory_address, current_offset);

			//We copied 4 so we knock down how much we have left
			remaining_copy_amount -= 4;

			//The current offset has now increased by 4
			current_offset += 4;

		/**
		 * More than 2 but less than 4 - copy 2 at a time
		 */
		} else if(remaining_copy_amount >= 2) {
			copy_pair = emit_2_byte_copy_pair(source_memory_address, destination_memory_address, current_offset);

			//We copied 2 so we knock down how much we have left
			remaining_copy_amount -= 2;

			//The current offset has now increased by 2
			current_offset += 2;

		/**
		 * Anything less is completely invalid and we should error - this likely means we have 
		 * an issue somewhere else in the system that needs to be addressed
		 */
		} else {
			fprintf(stderr, "Fatal Internal Compiler Error: Remaining copy amount for a memory copy was less than 2 bytes\n");
			exit(1);
		}

		/**
		 * Now that we have our copy pair, we can insert it all after the current
		 * last instruction that we have to work off of. Following the insertion
		 * we'll be sure to update the last instruction pointer to reflect the changes
		 */
		insert_instruction_after_given(copy_pair.load_instruction, last_instruction);
		insert_instruction_after_given(copy_pair.store_instruction, copy_pair.load_instruction);
		last_instruction = copy_pair.store_instruction;

	} while(remaining_copy_amount > 0);

	//Now we can delete the old memory copy instruction
	delete_statement(memory_copy_statement);

	//Give back the last instruction
	return last_instruction;
}


/**
 * Run through all function blocks and convert any memory copy statements that we find into load
 * and store statements. This function returns TRUE if we found at least one memory copy statement to
 * convert, because that will require us to trigger the simplifier
 */
static inline u_int8_t convert_memory_copy_statements_into_loads_and_stores(dynamic_array_t* function_blocks){
	//By default assume we converted nothing
	u_int8_t converted_memory_copy = FALSE;

	//Run through all of the blocks
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* current_block = dynamic_array_get_at(function_blocks, i);

		/**
		 * Run through the block and call out to the helper whenever we find
		 * a statement to convert
		 */
		instruction_t* cursor = current_block->leader_statement;
		while(cursor != NULL){
			if(cursor->statement_type == THREE_ADDR_CODE_MEMORY_COPY_STATEMENT){
				cursor = convert_memory_copy_statement_into_loads_and_stores(cursor);

				//Flag that we did this
				converted_memory_copy = TRUE;
			}

			cursor = cursor->next_statement;
		}
	}

	return converted_memory_copy;
}


/**
 * Will the given statement, when lowered, result in an FP comparison instruction being
 * used to set the condition codes. Note that not all statements that have FP operands
 * are guaranteed to do this, so we need to analyze these on a case-by-case basis
 *
 * In the event that this function is given a statement that we believe should never be
 * used to set condition codes we will panic and crash teh compiler
 */
static inline u_int8_t does_statement_use_fp_comparison(instruction_t* statement){
	/**
	 * On a case by case basis determine if we use floating point 
	 * comparison(UCOMISS/UCOMISD/COMISS/COMISD) or not
	 */
	switch(statement->statement_type){
		/**
		 * Logical not statements *WILL* eventually be lowered
		 * to use unordered comparison statements in the event
		 * that they have a float operand. As such, we'll need
		 * to return TRUE if the operand is a floating point value
		 */
		case THREE_ADDR_CODE_LOGICAL_NOT_STMT: {
			return IS_FLOATING_POINT(statement->type_storage.result_type);
		}

		/**
		 * Test if not zero statements also will eventually be lowered to
		 * use unordered comparison statements in the event that they have
		 * a float operand. As such, we'll just have to return whether or
		 * not the operand is a float
		 */
		case THREE_ADDR_CODE_TEST_IF_NOT_ZERO_STMT: {
			return IS_FLOATING_POINT(statement->type_storage.result_type);
		}

		/**
		 * For a BIN_OP_WITH_CONST statement, we have a special helper
		 * that will determine whether or not we end up using floating
		 * point comparison. This is all determine by the operator and
		 * the operand types
		 */
		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
		case THREE_ADDR_CODE_BIN_OP_STMT: {
			/**
			 * Only comparison operations(>, >=, <, <=, ==, !=) can ever
			 * lead to a float comparison being used as our branch conditional. 
			 * Things like float logical and/float logical or, when lowered, actually
			 * have a GP operation as their last operation, so they don't count here
			 */
			switch(statement->op){
				case L_THAN:
				case L_THAN_OR_EQ:
				case G_THAN:
				case G_THAN_OR_EQ:
				case DOUBLE_EQUALS:
				case NOT_EQUALS: {
					generic_type_t* operand_type = get_destination_type_for_binary_operation_instruction(statement);
					return IS_FLOATING_POINT(operand_type);
			 	}

				default: {
					return FALSE;
				}
			}
		}

		/**
		 * Bitwise NOT/NEG will never be used without an accompanying test if not
		 * zero statement so we do not need to worry about them
		 */
		case THREE_ADDR_CODE_BITWISE_NOT_STMT: {
		case THREE_ADDR_CODE_NEG_STATEMENT:
			return FALSE;
		}

		/**
		 * If somehow we find a statement that is not known to set condition codes, then that is an error and
		 * we will need to panic out here. This means that we're trying to branch using something that does not
		 * set condition codes
		 */
		default: {
			trigger_ice_panic("Statement that does not set condition codes was found as a dependency of conditional execution");
			return FALSE;
		}
	}
}


/**
 * Trace our way up the block to determine if the given variable relies on a floating point comparsion
 * or not. We are specifically looking to see if we come from a UCOMISS/UCOMISD statement or not. We will
 * crawl our way up the block starting at the given starting statement
 *
 * NOTE: if we cannot find where this variable comes from in the block we will trigger a panic. That should
 * absolutely never happen, and if it does something in the pipeline is messed up
 *
 * NOTE: Just because an operation has floating point operands does *NOT* necessarily mean that
 * we need to take that into account in the end. For example, float logical or's final condition
 * code setting statement is a regular bitwise and, which does not need to have parity flag setting
 * taken into account.
 */
static inline u_int8_t does_variable_come_from_fp_comparison(instruction_t* starting_statement, three_addr_var_t* variable){
	/**
	 * This should *NEVER* happen. We must always have something thta our comparison came from
	 */
	if(variable == NULL){
		trigger_ice_panic("NULL relies_on variable detected in fp comparison pipeline");
	}

	/**
	 * Starting at the given start statement, crawl our way up the
	 * block until we can find an assignee that matches our given variable
	 */
	instruction_t* cursor = starting_statement;
	while(cursor != NULL){
		/**
		 * If they are equal, then we use the special helper to determine whether
		 * the given instruction will eventually use an FP comparison or not. Once
		 * we've found this we are done so we return the result
		 */
		if(variables_equal(variable, cursor->operands.oir.assignee) == TRUE){
			return does_statement_use_fp_comparison(cursor);
		}

		cursor = cursor->previous_statement;
	}

	/**
	 * If we're ever unable to find the source of the "relies_on" variable within the block then
	 * this is a hard error. We will trigger a panic
	 */
	trigger_ice_panic("Unable to find a relies on variable for a branch statement within the given block");
	return FALSE;
}


/**
 * Now that we've done all of the simplification that we can, we will need to perform
 * some postprocessing of sorts on the CFG to get it fully ready for our instruction 
 * selection process. This postprocessing is another traversal of the function CFG, and
 * it does modify the instructions, but it will not modify control flow
 *
 * The current steps are:
 * 	1.) If we see a THREE_ADDR_CODE_MEMORY_REGION_INIT statement, we will delete it. These
 * 		have served their purpose and do not belong in the selector
 * 	2.) For all branches, we will trace our way up the block to determine if they rely
 * 		on a floating point comparison or not. We will flag them if they do. This is
 * 		very important for branch selection
 *
 * More context on floating point branching:
 * 	Conditional movement statements/branches that rely on floating point comparison need special handling
 * 	during instruction lowering because of the possibility of NaN. These NaN values have the chance to
 * 	set bits like the CF in situations where they normally would not be set for non-float values. We consider
 * 	NaN values as nonzero, so we need to add special parity jumps/handling in the event that we encounter
 * 	them. To ensure that we generate these parity checks only where appropriate, we will flag branches/conditional
 * 	movement statements that rely on floating point comparisons now if their "relies_on" field comes from
 * 	a floating point comparison. This flag will then be used during instruction selection to generate parity
 * 	bit checks when needed
 */
static void postprocess_function_cfg(dynamic_array_t* function_blocks){
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);

		/**
		 * Crawl through the entire block. We'll only need to perform the
		 * flagging operation for conditional moves and branch statements
		 */
		instruction_t* cursor = block->leader_statement;
		while(cursor != NULL){
			switch(cursor->statement_type){
				/**
				 * These statements have served their purpose by this point, so we
				 * can just delete them
				 */
				case THREE_ADDR_CODE_MEMORY_REGION_INITIALIZATION: {
					instruction_t* temp = cursor;
					cursor = cursor->next_statement;
					delete_statement(temp);
					break;
				}

				/**
				 * NOTE: Just because an operation has floating point operands does *NOT* necessarily mean that
				 * we need to take that into account in the end. For example, float logical or's final condition
				 * code setting statement is a regular bitwise and, which does not need to have parity flag setting
				 * taken into account.
				 */
				case THREE_ADDR_CODE_BRANCH_STMT:
				case THREE_ADDR_CODE_CONDITIONAL_MOVEMENT_STMT: {
					cursor->branch_info.branch_derives_from_float_comparison = does_variable_come_from_fp_comparison(cursor, cursor->relies_on);
					cursor = cursor->next_statement;
					break;
				}

				default: {
					cursor = cursor->next_statement;
					break;
				}
			}
		}
	}
}


/**
 * We'll make use of a while change algorithm here. We make passes
 * until we see the first pass where we experience no change at all.
 */
static void simplify(cfg_t* cfg){
	/**
	 * We will do each function individually for efficiency reasons. This way, if
	 * one function requires a lot of simplification, it will not drag the rest of the 
	 * functions along with it in each pass
	 */
	for(int32_t i = 0; i < cfg->function_entry_blocks.current_index; i++){
		/**
		 * Extract the function entry, function exit and function record
		 */
		basic_block_t* function_entry = dynamic_array_get_at(&(cfg->function_entry_blocks), i);
		basic_block_t* function_exit = dynamic_array_get_at(&(cfg->function_exit_blocks), i);
		symtab_function_record_t* function = function_entry->function_defined_in;
		dynamic_array_t* function_blocks = &(function->function_blocks);

		/**
		 * Before we do any simplifying, we need to remediate all of the function
		 * calls/system calls inside of this function. Function/system calls are
		 * currently given to the instruction selector in a simplified version of
		 * OIR that's meant to be portable and easy to work with for inlining 
		 * but does not represent the true complexity of a function/system call.
		 */
		perform_call_lowering_in_function(function_blocks);

		/**
		 * Run the simplifier for the first time after we do our call lowering. We will
		 * see the most simplification action in this step
		 */
		run_simplifier(function_blocks, function_entry);

		/**
		 * Once we're confident that we've done all of the simplifying that we can, we 
		 * will now attempt to run a global value numbering pass for this function. If
		 * this pass optimizes anything, we will then retrigger the simplifier
		 * to see if there are any more opportuntities
		 */
		u_int8_t simplification_occured = global_value_numbering_pass(function_entry, function_blocks);

		/**
		 * If we did do any global value numbering, then we'll need to come back
		 * and resimplify to make sure we haven't missed anything post-simplify
		 */
		if(simplification_occured == TRUE){
			/**
			 * Run mark and sweep. This will handle all control flow relation recomputation if the need arises
			 */
			simplification_type_t result = perform_mark_and_sweep_pass(function_blocks, function_entry, function_exit);

			/**
			 * If we ended up doing control flow simplification, we are going to need
			 * to reorder all of the blocks
			 */
			if(result == SIMPLIFICATION_INSTRUCTIONS_AND_CONTROL_FLOW){
				order_function_blocks(function_blocks, function_entry);
			}

			/**
			 * Run the simplifier after we've done mark and sweep. Be sure
			 * that we fix the use counts every time that we do this
			 */
			run_simplifier(function_blocks, function_entry);

		/**
		 * Otherwise we were not able to value number anything, but we still may have redundant instructions
		 * lying around. To fix this, we will now perform a mark and sweep pass but *no* additional simplifier
		 * pass
		 */
		} else {
			/**
			 * Run the mark and sweep pass. This will handle any control flow relation updates that are needed
			 */
			simplification_type_t result = perform_mark_and_sweep_pass(function_blocks, function_entry, function_exit);

			/**
			 * If we ended up doing control flow simplification, we are going to need
			 * to reorder all of the blocks
			 */
			if(result == SIMPLIFICATION_INSTRUCTIONS_AND_CONTROL_FLOW){
				order_function_blocks(function_blocks, function_entry);
			}
		}

		/**
		 * After we've done our global value numbering, we'll go through and determine if there
		 * are any control flow statements that can be proven to always take a certain path. If we find
		 * one that can, we will remove the control flow entirely and just make it take the
		 * path that we can prove it always would take
		 */
		perform_control_flow_elimination(function_blocks, function_entry, function_exit);

		/**
		 * Once we have done control flow elimination, we will now go through and and optimize
		 * branching assignments into conditional move chains where applicable and beneficial. This
		 * helper function will take care of all needed recomputation in the even that conditional
		 * moves are generated. It will also maximally convert if-else chains, so the result is 
		 * givne back in simplest possible form
		 */
		optimize_branching_assignments_where_possible(function_blocks, function_entry, function_exit);

		/**
		 * The second to last thing that we'll need to do is run through the function and
		 * convert all initializer statements from the high level OIR that they come to us
		 * in into lower-level OIR store statements. This is the final step in priming
		 * all instructions for instruction selection. This helper will return TRUE
		 * if we have at least one initializer that was simplified, which will tell us
		 * that we need to trigger the simplifier
		 */
		if(lower_all_initializer_statements(function_blocks) == TRUE){
			/**
			 * After we do all of this, one run final simplifier pass to ensure everything
			 * is in the simplest form that we can get it in
			 */
			run_simplifier(function_blocks, function_entry);
		}

		/*
		 * Now that we have everything simplified, we can convert any/all memory copy
		 * statements into equivalent load and store statements. This generates a large
		 * volume of instructions which is why we want to do it later on. If at any
		 * point we find that we've converted at least one instruciton, we will
		 * retrigger the simplifier
		 */
		if(convert_memory_copy_statements_into_loads_and_stores(function_blocks) == TRUE){
			/**
			 * Run the simplifier after we've done the conversion to make sure we are in
			 * as simple a form as we can get
			 */
			run_simplifier(function_blocks, function_entry);
		}

		/**
		 * Now that we've done all of the simplification that we can, we will need to perform
		 * some postprocessing of sorts on the CFG to get it fully ready for our instruction 
		 * selection process. This postprocessing is another traversal of the function CFG, and
		 * it does modify the instructions, but it will not modify control flow
		 *
		 * The current steps are:
		 * 	1.) If we see a THREE_ADDR_CODE_MEMORY_REGION_INIT statement, we will delete it. These
		 * 		have served their purpose and do not belong in the selector
		 * 	2.) For all branches, we will trace our way up the block to determine if they rely
		 * 		on a floating point comparison or not. We will flag them if they do. This is
		 * 		very important for branch selection
		 */
		postprocess_function_cfg(function_blocks);
	}
}


/**
 * Emit a PXOR instruction that's already been instruction selected. This is intended to
 * be used by the instruction selector when we need to insert pxor functions for clearing
 * SSE registers
 *
 * This is different from an actual PXOR. We are saying that this instruction exists exclusively
 * to do register clearing, and nothing more. This will warrant special treatment
 * in the register allocator because we are not counting any sources here
 */
static inline instruction_t* emit_sse_register_clear_instruction(three_addr_var_t* target){
	//First allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Set the type
	instruction->instruction_type = PXOR_CLEAR;

	//We just have something that we're clearing here
	instruction->operands.x86.destination_register = target;

	//Now give it back
	return instruction;
}


/**
 * Emit an XORQ instruction that's already been instruciton selected. This instruction exists specifically
 * to wipe out a given register(usually the error register when a function returns). This warrants
 * special treatment in the register allocator because we are not counting any sourced
 */
static inline instruction_t* emit_gp_register_clear_instruction(three_addr_var_t* target){
	//First allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	switch(target->variable_size){
		case QUAD_WORD:
			instruction->instruction_type = XORQ_CLEAR;
			break;

		case DOUBLE_WORD:
			instruction->instruction_type = XORL_CLEAR;
			break;
		
		case WORD:
			instruction->instruction_type = XORW_CLEAR;
			break;

		case BYTE:
			instruction->instruction_type = XORB_CLEAR;
			break;

		//Should be unreachable
		default:
			fprintf(stderr, "Fatal internal compiler error, undefined variable type encountered in clear instruction\n");
			exit(1);
	}
	
	instruction->operands.x86.destination_register = target;

	return instruction;
}


/**
 * Select the appropriate move instruction based on the source & destination
 * sizes, the destination signedness, and anything else that we may need
 *
 * We need to know if the source is a known "clean" SSE value. SSE values are not known
 * to be clean unless we've made them ourselves in the function, so for example,
 * a register parameter in an XMM register would be assumed dirty. This affects whether
 * we use instructions like movss or movaps for floating point values
 *
 * Additionally, for any converting move instructions, we will need to have zeroing logic
 * placed in front of the instruction *if* the destination is an XMM register to maintain
 * this "clean" register idea
 */
static instruction_type_t select_move_instruction(variable_size_t destination_size, variable_size_t source_size, u_int8_t destination_signed, alignment_type_t alignment, memory_access_type_t memory_access_type){
	//These two have the same size, we can select easily
	//and be out of here
	if(destination_size == source_size){
		switch(destination_size) {
			case BYTE:
				return MOVB;

			case WORD:
				return MOVW;

			case DOUBLE_WORD:
				return MOVL;

			case QUAD_WORD:
				return MOVQ;

			case SINGLE_PRECISION:
				return MOVSS;

			case DOUBLE_PRECISION:
				return MOVSD;

			/**
			 * For the double quad word type, we guarantee that the
			 * source and destination sizes will be the same
			 */
			case DOUBLE_QUAD_WORD:
				switch(memory_access_type){
					case NO_MEMORY_ACCESS:
						return MOVDQA;

					//Load - we use MOVDQx
					case READ_FROM_MEMORY:
						/**
						 * If the source is aligned, we will be using the 
						 * aligned instruction. If it cannot be guaranteed
						 * to be aligned, then we will use the unaligned
						 * instruction
						 */
						switch(alignment){
							case ALIGNMENT_TYPE_DONT_CARE:
							case ALIGNMENT_TYPE_NOT_GUARANTEED:
								return MOVDQU;
							case ALIGNMENT_TYPE_GUARANTEED:
								return MOVDQA;
						}

					case WRITE_TO_MEMORY:
						/**
						 * If we are writing to a guaranteed to be aligned
						 * chunk of memory, we will use MOVAPS. If we are
						 * not writing from a guaranteed to be aligned
						 * region of memory, we will be using MOVUPS
						 */
						switch(alignment){
							case ALIGNMENT_TYPE_DONT_CARE:
							case ALIGNMENT_TYPE_NOT_GUARANTEED:
								return MOVUPS;
							case ALIGNMENT_TYPE_GUARANTEED:
								return MOVAPS;
						}
				}

			default:
				printf("Fatal internal compiler error: undefined/invalid variable size encountered in move instruction selector\n");
				exit(1);
		}
	}

	/**
	 * Since we know that the sizes are different, we will need to do some more complicated
	 * switching logic in here
	 */
	switch(source_size){
		case SINGLE_PRECISION:
			switch(destination_size){
				case DOUBLE_PRECISION:
					return CVTSS2SD;

				case DOUBLE_WORD:
					return CVTTSS2SIL;

				case QUAD_WORD:
					return CVTTSS2SIQ;

				default:
					printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in single precision move selector\n");
					exit(1);
			}

			break;

		case DOUBLE_PRECISION:
			switch(destination_size){
				case SINGLE_PRECISION:
					return CVTSD2SS;

				case DOUBLE_WORD:
					return CVTTSD2SIL;

				case QUAD_WORD:
					return CVTTSD2SIQ;

				default:
					printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in double precision move selector\n");
					exit(1);
			}

			break;

		case BYTE:
			switch(destination_size){
				case WORD:
					if(destination_signed == TRUE){
						return MOVSBW;
					} else {
						return MOVZBW;
					}

				case DOUBLE_WORD:
					if(destination_signed == TRUE){
						return MOVSBL;
					} else {
						return MOVZBL;
					}

				case QUAD_WORD:
					if(destination_signed == TRUE){
						return MOVSBQ;
					} else{
						return MOVZBQ;
					}

				default:
					printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in byte move selector\n");
					exit(1);
			}

			break;

		case WORD:
			switch(destination_size){
				case DOUBLE_WORD:
					if(destination_signed == TRUE){
						return MOVSWL;
					} else {
						return MOVZWL;
					}

				case QUAD_WORD:
					if(destination_signed == TRUE){
						return MOVSWQ;
					} else {
						return MOVZWQ;
					}

				default:
					printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in word move selector\n");
					exit(1);
			}

			break;

		case DOUBLE_WORD:
			switch(destination_size){
				case SINGLE_PRECISION:
					return CVTSI2SSL;

				case DOUBLE_PRECISION:
					return CVTSI2SDL;

				case QUAD_WORD:
					if(destination_signed == TRUE){
						return MOVSLQ;
					} else {
						//If it's unsigned, we are able to do the implicit
						//conversion here
						return MOVQ;
					}

				default:
					printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in double word move selector\n");
					exit(1);
			}

			break;

		case QUAD_WORD:
			switch(destination_size){
				case SINGLE_PRECISION:
					return CVTSI2SSQ;

				case DOUBLE_PRECISION:
					return CVTSI2SDQ;

				default:
					printf("Fatal internal compiler error: undefined/invalid destination variable size %d encountered in quad word move selector\n", destination_size);
					exit(1);
			}

			break;

		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in converting move selector\n");
			exit(1);
	}
}


/**
 * Emit an xorps/xorpd instruction directly
 *
 * NOTE: this function assumes that the caller is already past the instruction simplification
 * step and in the selection step, so this function will return an xorps/xorpd with the variables
 * already in the right place for instruction selection
 */
static inline instruction_t* emit_direct_xmm_xorpX_instruction(three_addr_var_t* destination, three_addr_var_t* source){
	//First we allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Go based on what kind of destination we've got
	switch(destination->variable_size){
		case DOUBLE_PRECISION:
			instruction->instruction_type = XORPD;
			break;

		case SINGLE_PRECISION:
			instruction->instruction_type = XORPS;
			break;

		//This should neverf happen
		default:
			printf("Fatal internal compiler error: unrecognized type size in xorpd/xorps emitted\n");
			exit(1);
	}

	//Preselected means that this is happening at the selector level, so we will be
	//populating destination/source slots off the bat
	instruction->operands.x86.destination_register = destination;
	instruction->operands.x86.source_register1 = source;

	return instruction;
}


/**
 * Emit and insert a move instruction based on the order given. We specifically have things this way
 * because due to how byte/short to float/double conversions work, it is possible that we will
 * generate more than one instruction to do this
 */
static instruction_t* emit_and_insert_move_instruction(three_addr_var_t* destination, three_addr_var_t* source, instruction_t* relative_instruction, insertion_order_t insertion_order){
	//The "true_source" is what we'll need to use after type conversions
	three_addr_var_t* true_source = source;
	three_addr_var_t* intermediate_destination;

	/**
	 * Is the desired type a 64 bit integer *and* the source type a U32 or I32? If this is the case, then 
	 * movzx functions are actually invalid because x86 processors operating in 64 bit mode automatically
	 * zero pad when 32 bit moves happen
	 */
	if(is_type_unsigned_64_bit(destination->type) == TRUE && is_type_32_bit_int(true_source->type) == TRUE){
		//Emit a variable copy of the source
		true_source = emit_var_copy(true_source);

		//Reassign it's type to be the desired type
		true_source->type = destination->type;

		//Select the size appropriately after the type is reassigned
		true_source->variable_size = get_type_size(destination->type);

	/**
	 * Another possibility - are we moving into a floating point
	 * destination type? If so, we need to account for the (uncommon)
	 * case where the user is moving from an 8/16 bit source into an f32/f64.
	 * This is not natively supported in x86 assembly, but we support it,
	 * so we'll do so here
	 */
	} else if(is_type_floating_point(destination->type) == TRUE) {
		//Holder in case we need it
		instruction_t* intermediate_move;

		//Go based on what the source is
		switch(source->type->basic_type_token){
			//Unsigned values
			case BOOL:
			case U8:
			case U16:
				//Allocate it
				intermediate_move = calloc(1, sizeof(instruction_t));

				//We'll have a new true source for later
				intermediate_destination = emit_temp_var(u32);

				//We will go from the true source to the intermediary destination
				intermediate_move->operands.x86.destination_register = intermediate_destination;
				intermediate_move->operands.x86.source_register1 = true_source;

				//Let the helper get the converting move for us
				intermediate_move->instruction_type = select_move_instruction(get_type_size(intermediate_destination->type), get_type_size(true_source->type), FALSE, ALIGNMENT_TYPE_DONT_CARE, NO_MEMORY_ACCESS);

				//Based on the instructions, we will insert this appropriately
				switch(insertion_order){
					case INSERTION_ORDER_BEFORE:
						//Put this in before the given value - no need to change anything here
						insert_instruction_before_given(intermediate_move, relative_instruction);
						break;

					case INSERTION_ORDER_AFTER:
						/**
						 * Put this in after the given value, we'll need to update the relative 
						 * instruction for later
						 */
						insert_instruction_after_given(intermediate_move, relative_instruction);
						relative_instruction = intermediate_move;
						break;
				}

				//Once this is all done, our true source is the intermediate destination
				true_source = intermediate_destination;
				
				break;

			//Unsigned values
			case CHAR:
			case I8:
			case I16:
				//Allocate it
				intermediate_move = calloc(1, sizeof(instruction_t));

				//We'll have a new true source for later
				intermediate_destination = emit_temp_var(i32);

				//We will go from the true source to the intermediary destination
				intermediate_move->operands.x86.destination_register = intermediate_destination;
				intermediate_move->operands.x86.source_register1 = true_source;

				//Let the helper get the converting move for us
				intermediate_move->instruction_type = select_move_instruction(get_type_size(intermediate_destination->type), get_type_size(true_source->type), TRUE, ALIGNMENT_TYPE_DONT_CARE, NO_MEMORY_ACCESS);

				//Based on the instructions, we will insert this appropriately
				switch(insertion_order){
					case INSERTION_ORDER_BEFORE:
						//Put this in before the given value - no need to change anything here
						insert_instruction_before_given(intermediate_move, relative_instruction);
						break;

					case INSERTION_ORDER_AFTER:
						/**
						 * Put this in after the given value, we'll need to update the relative 
						 * instruction for later
						 */
						insert_instruction_after_given(intermediate_move, relative_instruction);
						relative_instruction = intermediate_move;
						break;
				}

				//Once this is all done, our true source is the intermediate destination
				true_source = intermediate_destination;

				break;

			//By default just do nothing
			default:
				break;
		}
	}

	//Once we're down here and done with everything, we can now emit the true move
	instruction_t* move_instruction = calloc(1, sizeof(instruction_t));

	//Emit the actual move here
	move_instruction->instruction_type = select_move_instruction(get_type_size(destination->type), get_type_size(true_source->type), is_type_signed(destination->type), ALIGNMENT_TYPE_DONT_CARE, NO_MEMORY_ACCESS);

	//Update the source/dest
	move_instruction->operands.x86.source_register1 = true_source;
	move_instruction->operands.x86.destination_register = destination;

	//Now based on the insertion type we put this in
	switch(insertion_order){
		case INSERTION_ORDER_BEFORE:
			insert_instruction_before_given(move_instruction, relative_instruction);
			break;

		case INSERTION_ORDER_AFTER:
			insert_instruction_after_given(move_instruction, relative_instruction);
			break;
	}

	/**
	 * If this is an integer to SSE conversion, we will need to emit a PXOR clear
	 * instruction beforehand to wipe out the SSE register. We handle this here
	 */
	if(is_integer_to_sse_conversion_instruction(move_instruction->instruction_type) == TRUE){
		//Emit a clear for the destination
		instruction_t* pxor_clear = emit_sse_register_clear_instruction(destination);

		//This goes in immediately before the move instruction itself
		insert_instruction_before_given(pxor_clear, move_instruction);
	}

	//We always give back the last instruction we inserted, just in case the user wants to rebuild the window around it
	return move_instruction;
}



/**
 * Emit a movX instruction
 *
 * This movement instruction will handle all converting move logic internally
 */
static instruction_t* emit_move_instruction(three_addr_var_t* destination, three_addr_var_t* source){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	/**
	 * Is the desired type a 64 bit integer *and* the source type a U32 or I32? If this is the case, then 
	 * movzx functions are actually invalid because x86 processors operating in 64 bit mode automatically
	 * zero pad when 32 bit moves happen
	 */
	if(is_type_unsigned_64_bit(destination->type) == TRUE && is_type_32_bit_int(source->type) == TRUE){
		//Emit a variable copy of the source
		source = emit_var_copy(source);

		//Reassign it's type to be the desired type
		source->type = destination->type;

		//Select the size appropriately after the type is reassigned
		source->variable_size = get_type_size(destination->type);
	}

	//Link to the helper to select the instruction
	instruction->instruction_type = select_move_instruction(get_type_size(destination->type), get_type_size(source->type), is_type_signed(destination->type), ALIGNMENT_TYPE_DONT_CARE, NO_MEMORY_ACCESS);

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;
	instruction->operands.x86.source_register1 = source;

	//And now we'll give it back
	return instruction;
}


/**
 * Handle a simple movement instruction. In this context, simple just means that
 * we have a source and a destination, and now address calculation moves in between
 *
 * NOTE: Even though this does not take in an instruction window as a parameter, this
 * will insert instructions before the given one in certain special scenarios(short/byte)
 * to float/double
 */
static void handle_register_movement_instruction(instruction_t* instruction){
	//For any type adjusting that we need(down below)
	three_addr_var_t* type_adjusted_op1;

	//For any converting moves that we need to do
	instruction_t* converting_move;

	//Extract the assignee and the op1
	three_addr_var_t* assignee = instruction->operands.oir.assignee;
	three_addr_var_t* op1 = instruction->operands.oir.operand1;
	
	/**
	 * Is the desired type a 64 bit integer *and* the source type a U32 or I32? If this is the case, then 
	 * movzx functions are actually invalid because x86 processors operating in 64 bit mode automatically
	 * zero pad when 32 bit moves happen
	 */
	if(is_type_unsigned_64_bit(assignee->type) == TRUE){
		//We only case if the op1 is a 32 bit int
		if(is_type_32_bit_int(op1->type) == TRUE){
			//Emit a variable copy of the source
			op1 = emit_var_copy(op1);

			//Reassign it's type to be the desired type
			op1->type = assignee->type;

			//Select the size appropriately after the type is reassigned
			op1->variable_size = get_type_size(op1->type);
		}

	/**
	 * If we have a case where we are trying to move an 8/16 bit
	 * value into an f32/f64 value, unfortunately no x86-64 instructions
	 * exist to do that conversion. Instead, we'll need to first convert
	 * this value into a 32 bit integer, and then convert that into
	 * a floating point value
	 */
	} else if(is_type_floating_point(assignee->type) == TRUE){
		switch(op1->type->basic_type_token){
			//Signed values, we will use an i32
			case CHAR:
			case I8:
			case I16:
				//Move the old value into an i32 slot
				type_adjusted_op1 = emit_temp_var(i32);
				converting_move = emit_move_instruction(type_adjusted_op1, op1);

				//This goes before our given instruction
				insert_instruction_before_given(converting_move, instruction);

				//Our real op1 is now where this one came from
				op1 = converting_move->operands.x86.destination_register;

				break;

			//Unsigned values, we'll use a u32
			case BOOL:
			case U8:
			case U16:
				//Move the old value into a u32 slot
				type_adjusted_op1 = emit_temp_var(u32);
				converting_move = emit_move_instruction(type_adjusted_op1, op1);

				//This goes before our given instruction
				insert_instruction_before_given(converting_move, instruction);

				//Our real op1 is now where this one came from
				op1 = converting_move->operands.x86.destination_register;

				break;

			//Everything else do nothing
			default:
				break;
		}
	}

	//We have both a destination and source size to look at here
	variable_size_t destination_size = get_type_size(assignee->type);
	variable_size_t source_size = get_type_size(op1->type);

	//Let the helper rule determine what our instruction is
	instruction->instruction_type = select_move_instruction(destination_size, source_size, is_type_signed(assignee->type), ALIGNMENT_TYPE_DONT_CARE, NO_MEMORY_ACCESS);

	/**
	 * If we have a conversion instruction that has an SSE destination, we need to emit
	 * a special "pxor" statement beforehand to completely wipe out said register
	 */
	if(is_integer_to_sse_conversion_instruction(instruction->instruction_type) == TRUE){
		//We need to completely zero out the destination register here, so we will emit a pxor to do
		//just that
		instruction_t* pxor_instruction = emit_sse_register_clear_instruction(instruction->operands.oir.assignee);

		//Get this in right before the given
		insert_instruction_before_given(pxor_instruction, instruction);
	}

	//Set the sources and destinations
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;
	//We need to ensure that we're using the real op1 here
	instruction->operands.x86.source_register1 = op1;
}


/**
 * Handle an ollie truncating assignment instruction, where the source operand's
 * size is larger than the destination's size
 *
 * We know that the result variable(assignee in this case) is already of the proper
 * type and is being used by other instructions down the line. As such the very
 * last assignee in our chain must be that assignee
 *
 * NOTE: it is assumed that the truncating cast is always the first instruction
 * in the window
 */
static void handle_truncating_assignment_instruction(instruction_window_t* window){
	//Extract the instruction that we're after
	instruction_t* truncating_cast = window->instruction1;

	//Extract these both for convenience
	three_addr_var_t* destination = truncating_cast->operands.oir.assignee;
	three_addr_var_t* source = truncating_cast->operands.oir.operand1;

	//Extract the types as well
	generic_type_t* destination_type = destination->type;
	generic_type_t* source_type = source->type;

	/**
	 * For enum types, we don't want to be using the actaul enum type as it's
	 * not accurate to the underlying mechanics. Instead we will extract
	 * the equivalent integer type
	 */
	if(destination_type->type_class == TYPE_CLASS_ENUMERATED){
		destination_type = destination_type->internal_values.enum_integer_type;
	}

	if(source_type->type_class == TYPE_CLASS_ENUMERATED){
		source_type = source_type->internal_values.enum_integer_type;
	}

	/**
	 * Depending on what we're truncating to/from, we will need to
	 * perform different steps. Floating point values present larger
	 * challenges than integers due to the potential need for a multi-step conversion
	 *
	 * NOTE: all truncating moves happen between basic types. This assumption
	 * allows us to use the basic type token here for everything
	 */
	switch(source_type->basic_type_token){
		case BOOL:
		case CHAR:
		case I8:
		case U8:
		case U16:
		case I16:
		case I32:
		case U32:
		case I64:
		case U64:
			switch(destination_type->basic_type_token){
				/**
				 * Case 1: Larger Integer -Truncate-> Small Integer
				 *
				 * In this case all we need to do is emit a regular assignment
				 * with a clone of the destination of the right size. Then
				 * the destination of the smaller size can be used as is
				 */
				case BOOL:
				case CHAR:
				case I8:
				case U8:
				case U16:
				case I16:
				case I32:
				case U32:
				case I64:
				case U64: {
					//clone it
					three_addr_var_t* destination_clone = emit_var_copy(destination);

					//give it the the type that we already have
					destination_clone->type = source_type;
					destination_clone->variable_size = get_type_size(source_type);

					/**
					 * let the helper emit our regular register movement
					 */
					instruction_t* regular_movement = emit_register_movement_instruction_directly(destination_clone, source);

					//insert this before the truncating cast and then scrap the truncating cast
					insert_instruction_before_given(regular_movement, truncating_cast);
					delete_statement(truncating_cast);

					//rebuild our window around the new instruction and get out
					reconstruct_window(window, regular_movement);
					return;
				}

				/**
				 * Case 2: Larger Integer -Truncate-> Smaller Float
				 *
				 * The only real case that we would have for this is going from an I64
				 * down to an F32. I64 -> F64 is a standard non-truncating conversion
				 * that we do not need to worry about
				 *
				 * f32_var <-truncate- i64_var
				 *
				 * We will use the cvtsi2ssq(convert scalar integer(quad word) to scalar single precision float)
				 * assembly instruction to do this
				 */
				case F32: {
					//We first need an SSE register clear(PXOR_CLEAR) instruction for the destination
					instruction_t* clear_instruction = emit_sse_register_clear_instruction(destination);
					insert_instruction_before_given(clear_instruction, truncating_cast);

					//Now we will convert the truncating cast into a ctsi2ssq instruction
					truncating_cast->operands.x86.destination_register = destination;
					truncating_cast->operands.x86.source_register1 = source;
					truncating_cast->instruction_type = CVTSI2SSQ;

					//Rebuild around the truncating cast and get out
					reconstruct_window(window, truncating_cast);
					return;
				}

				default:
					fprintf(stderr, "Fatal internal compiler error: invalid destination type for truncating cast detected\n");
					exit(1);
			}

		case F32:
			/**
			 * Case 3(part 1): Larger float -Truncate-> smaller integer
			 *
			 * This specifically is the handling for the F32 case. We know that whatever
			 * value we end up with on the other side must be less than 4 bytes
			 *
			 * small_int_var <-truncate- f32_var
			 *
			 * We will use the cvttss2sil to first convert this to an i32. We will then perform
			 * the procedure from case 1 to get that i32 into the smaller integer that we want
			 */
			switch(destination_type->basic_type_token){
				case CHAR:
				case BOOL:
				case I8:
				case U8:
				case I16:
				case U16: {
					//First create a copy of our destination that is an i32 type
					three_addr_var_t* destination_clone = emit_var_copy(destination);
					destination_clone->type = i32;
					destination_clone->variable_size = get_type_size(i32);

					//Reuse the truncating cast instruction for efficiency
					truncating_cast->operands.x86.destination_register = destination_clone;
					truncating_cast->operands.x86.source_register1 = source;
					truncating_cast->instruction_type = CVTTSS2SIL;

					//Rebuild the window and get out
					reconstruct_window(window, truncating_cast);
					return;
				}

				default:
					fprintf(stderr, "Fatal internal compiler error: invalid destination type for truncating cast detected\n");
					exit(1);
			}


		case F64:
			/**
			 * Case 3(part 1): Larger float -Truncate-> smaller integer/smaller float
			 *
			 * This is specifically handling for the F64 case. We know that whatever we're
			 * trying to fit this into is less than 8 bytes. For the case of an f32, we use
			 * the cvtsd2ss instruction. In any other case, we use the cvttsd2sil to first convert
			 * to an i32, and then do more from there as needed following the other procedures
			 * in case 1
			 */
			switch(destination_type->basic_type_token){
				case CHAR:
				case BOOL:
				case I8:
				case U8:
				case I16:
				case U16: {
					//First create a copy that is i32 sized
					three_addr_var_t* destination_clone = emit_var_copy(destination);
					destination_clone->type = i32;
					destination_clone->variable_size = get_type_size(i32);

					//Reuse the truncating cast instruction as a CVTTSD2SIL
					truncating_cast->operands.x86.destination_register = destination_clone;
					truncating_cast->operands.x86.source_register1 = source;
					truncating_cast->instruction_type = CVTTSD2SIL;

					//Rebuild the window around the truncating cast
					reconstruct_window(window, truncating_cast);
					return;
				}

				/**
				 * For 32 bit integers, x86 provides the CVTTSD2SIL instruction already
				 * so this is actually supported fully at a hardware level. We will not 
				 * need to make a dummy destination or anything
				 */
				case I32:
				case U32: {
					//Reuse the truncating cast instruction as a CVTTSD2SIL
					truncating_cast->operands.x86.destination_register = destination;
					truncating_cast->operands.x86.source_register1 = source;
					truncating_cast->instruction_type = CVTTSD2SIL;

					//Rebuild the window around the truncating cast
					reconstruct_window(window, truncating_cast);
					return;
				}

				/**
				 * For an F64 to F32, we can use the built in CVTSD2SS to go from single
				 * precision to double precision
				 */
				case F32: {
					//Reuse the truncating cast instruction as a CVTSD2SS 
					truncating_cast->operands.x86.destination_register = destination;
					truncating_cast->operands.x86.source_register1 = source;
					truncating_cast->instruction_type = CVTSD2SS;

					//Rebuild the window around the truncating cast
					reconstruct_window(window, truncating_cast);
					return;
				}
				
				default:
					fprintf(stderr, "Fatal internal compiler error: invalid destination type for truncating cast detected\n");
					exit(1);
			}

		default:
			fprintf(stderr, "Fatal internal compiler error: invalid source type for truncating cast detected\n");
			exit(1);
	}
}


/**
 * Emit a movX instruction with a constant
 *
 * This is used for when we need extra moves(after a division/modulus)
 */
instruction_t* emit_constant_move_instruction(three_addr_var_t* destination, three_addr_const_t* source){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//We set the size based on the destination 
	variable_size_t size = get_type_size(destination->type);

	switch (size) {
		case BYTE:
			instruction->instruction_type = MOVB;
			break;
		case WORD:
			instruction->instruction_type = MOVW;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = MOVL;
			break;
		case QUAD_WORD:
			instruction->instruction_type = MOVQ;
			break;
		//Should never reach this
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in constant move instruction\n");
			exit(1);
	}

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;
	instruction->operands.x86.source_immediate = source;

	//And now we'll give it back
	return instruction;
}


/**
 * Directly emit a conditional move instruction based on the instruction type directly given. This conditional
 * move will already be in x86 form so no additional instruction selection will be needed
 */
static inline instruction_t* emit_conditional_move_instruction_directly(three_addr_var_t* destination_register, three_addr_var_t* source_register, three_addr_var_t* relies_on, instruction_type_t instruction_type){
	instruction_t* conditional_movement = calloc(1, sizeof(instruction_t));

	conditional_movement->instruction_type = instruction_type;
	conditional_movement->operands.x86.destination_register = destination_register;
	conditional_movement->operands.x86.source_register1 = source_register;
	conditional_movement->relies_on = relies_on;

	return conditional_movement;
}


/**
 * Select the appropriate conditional move based on the destination size
 * and conditional
 *
 * NOTE: this assumes that the comparison result does not come from an FP comparison
 */
static inline instruction_type_t select_conditional_move_instruction(variable_size_t size, conditional_movement_type_t movement_type){
	switch(movement_type){
		case MOVE_NE: {
			switch(size){
				case WORD:
					return CMOVNEW;
				case DOUBLE_WORD:
					return CMOVNEL;
				case QUAD_WORD:
					return CMOVNEQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_E: {
			switch(size){
				case WORD:
					return CMOVEW;
				case DOUBLE_WORD:
					return CMOVEL;
				case QUAD_WORD:
					return CMOVEQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}
		
		case MOVE_Z: {
			switch(size){
				case WORD:
					return CMOVZW;
				case DOUBLE_WORD:
					return CMOVZL;
				case QUAD_WORD:
					return CMOVZQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_NZ: {
			switch(size){
				case WORD:
					return CMOVNZW;
				case DOUBLE_WORD:
					return CMOVNZL;
				case QUAD_WORD:
					return CMOVNZQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_L: {
				switch(size){
				case WORD:
					return CMOVLW;
				case DOUBLE_WORD:
					return CMOVLL;
				case QUAD_WORD:
					return CMOVLQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_LE: {
			switch(size){
				case WORD:
					return CMOVLEW;
				case DOUBLE_WORD:
					return CMOVLEL;
				case QUAD_WORD:
					return CMOVLEQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_G: {
			switch(size){
				case WORD:
					return CMOVGW;
				case DOUBLE_WORD:
					return CMOVGL;
				case QUAD_WORD:
					return CMOVGQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_GE: {
			switch(size){
				case WORD:
					return CMOVGEW;
				case DOUBLE_WORD:
					return CMOVGEL;
				case QUAD_WORD:
					return CMOVGEQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_A: {
			switch(size){
				case WORD:
					return CMOVAW;
				case DOUBLE_WORD:
					return CMOVAL;
				case QUAD_WORD:
					return CMOVAQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_AE: {
			switch(size){
				case WORD:
					return CMOVAEW;
				case DOUBLE_WORD:
					return CMOVAEL;
				case QUAD_WORD:
					return CMOVAEQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_B: {
			switch(size){
				case WORD:
					return CMOVBW;
				case DOUBLE_WORD:
					return CMOVBL;
				case QUAD_WORD:
					return CMOVBQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		case MOVE_BE: {
			switch(size){
				case WORD:
					return CMOVBEW;
				case DOUBLE_WORD:
					return CMOVBEL;
				case QUAD_WORD:
					return CMOVBEQ;
				default:
					trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
					return NO_INSTRUCTION_SELECTED;
			}
		}

		default: {
			trigger_ice_panic("Invalid/unsupported variable size detected in conditional move instruction");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Handle a regular conditional move that does *NOT* need to account for any floating point parity
 * flag possibilites. For these conditional moves we do not need to add any extra consideration
 * for inverse branches when compared to normal branches
 *
 * The standard pattern goes something like this:
 * x_4 <- MOVE_E t1 else t4
 * 
 * Becomes:
 * x_4 <- t4
 * cmove x_4, t1
 *
 * We always unconditionally assign the else, and then overwrite it with our actual value if
 * the conditional move works
 *
 * NOTE: This function returns a pointer to the very last instruction that it has produced
 */
static instruction_t* handle_conditional_move_without_float_parity_consideration(instruction_t* conditional_move){
	/**
	 * Cache the destination type & assignee for needed comparisons
	 */
	three_addr_var_t* assignee = conditional_move->operands.oir.assignee;
	generic_type_t* destination_type = assignee->type;

	/**
	 * We know that the if assignee will always be a variable so we can extract it now
	 */
	three_addr_var_t* if_assignee = conditional_move->operands.oir.operand1;
	variable_size_t destination_size = get_type_size(destination_type);

	/**
	 * If the if-assignee requires a converting move, now is the time for us to insert
	 * it. These do not set condition codes so we should be good here
	 */
	if(is_converting_move_required(destination_type, if_assignee->type) == TRUE){
		if_assignee = create_and_insert_converting_move_instruction(conditional_move, if_assignee, destination_type);
	}

	/**
	 * The second operand has the option of being either a constant or a regular
	 * value. If it is a regular value, then we will emit an unconditional move
	 * into the destitination. If it is a constant then we just do a constant move
	 */
	three_addr_var_t* else_destination = emit_var_copy(assignee);
	if(conditional_move->operands.oir.operand2 != NULL){
		three_addr_var_t* else_assignee = conditional_move->operands.oir.operand2;

		/**
		 * Any required converting moves happen here
		 */
		if(is_converting_move_required(destination_type, else_assignee->type) == TRUE){
			else_assignee = create_and_insert_converting_move_instruction(conditional_move, else_assignee, destination_type);
		}

		/**
		 * Now we can emit and insert the assignment
		 */
		instruction_t* else_assignment = emit_move_instruction(else_destination, else_assignee);
		insert_instruction_before_given(else_assignment, conditional_move);

	} else {
		/**
		 * For this we just need a plain constant assignment. No converting moves are required
		 */
		instruction_t* constant_assignment = emit_constant_move_instruction(else_destination, conditional_move->operands.oir.constant_operand);
		insert_instruction_before_given(constant_assignment, conditional_move);
	}

	/**
	 * If we have a destination that is a byte, that will actually not work for converting
	 * moves because x86 does not support it. We will force these movements to be word
	 * sized by forcing all of the operands to be word sized for now
	 *
	 * NOTE: if this is needed for the else assignee we will do that at the point where
	 * the else assignee is needed. In most cases it won't be so we won't do that here
	 */
	if(destination_size == BYTE){
		assignee = emit_var_copy(assignee);
		if_assignee = emit_var_copy(if_assignee);

		/**
		 * Force both new versions to be word-sized
		 */
		assignee->type = i16;
		assignee->variable_size = WORD;
		if_assignee->type = i16;
		if_assignee->variable_size = WORD;

		/**
		 * Set this so that the conditional move selector works
		 */
		destination_size = WORD;
	}

	/**
	 * Select the instruction type and update the destination register and source register. Note
	 * that once we do this we've destroyed the relationship between this and the else assignee.
	 * This means that beyond this point traditional mark and sweep will not work if we tried to
	 * do it
	 */
	conditional_move->instruction_type = select_conditional_move_instruction(destination_size, conditional_move->movement_type);
	conditional_move->operands.x86.destination_register = assignee;
	conditional_move->operands.x86.source_register1 = if_assignee;
	return conditional_move;
}


/**
 * Select the given cmovbeX given the size. Panics on invalid input
 */
static inline instruction_type_t select_cmovbeX_given_size(variable_size_t size){
	switch(size){
		case WORD:
			return CMOVBEW;
		case DOUBLE_WORD:
			return CMOVBEL;
		case QUAD_WORD:
			return CMOVBEQ;
		default: {
			trigger_ice_panic("Invalid cmovbeX size requested");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Select the given cmovbX given the size. Panics on invalid input
 */
static inline instruction_type_t select_cmovbX_given_size(variable_size_t size){
	switch(size){
		case WORD:
			return CMOVBW;
		case DOUBLE_WORD:
			return CMOVBL;
		case QUAD_WORD:
			return CMOVBQ;
		default: {
			trigger_ice_panic("Invalid cmovbX size requested");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Select the given cmovneX given the size. Panics on invalid input
 */
static inline instruction_type_t select_cmovneX_given_size(variable_size_t size){
	switch(size){
		case WORD:
			return CMOVNEW;
		case DOUBLE_WORD:
			return CMOVNEL;
		case QUAD_WORD:
			return CMOVNEQ;
		default: {
			trigger_ice_panic("Invalid cmovneX size requested");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Select the given cmoveX given the size. Panics on invalid input
 */
static inline instruction_type_t select_cmoveX_given_size(variable_size_t size){
	switch(size){
		case WORD:
			return CMOVEW;
		case DOUBLE_WORD:
			return CMOVEL;
		case QUAD_WORD:
			return CMOVEQ;
		default: {
			trigger_ice_panic("Invalid cmoveX size requested");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Select the given cmovaeX given the size. Panics on invalid input
 */
static inline instruction_type_t select_cmovaeX_given_size(variable_size_t size){
	switch(size){
		case WORD:
			return CMOVAEW;
		case DOUBLE_WORD:
			return CMOVAEL;
		case QUAD_WORD:
			return CMOVAEQ;
		default: {
			trigger_ice_panic("Invalid cmovaeX size requested");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Select the given cmovaX given the size. Panics on invalid input
 */
static inline instruction_type_t select_cmovaX_given_size(variable_size_t size){
	switch(size){
		case WORD:
			return CMOVAW;
		case DOUBLE_WORD:
			return CMOVAL;
		case QUAD_WORD:
			return CMOVAQ;
		default: {
			trigger_ice_panic("Invalid cmovaX size requested");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Select the given cmovpX given the size. Panics on invalid input
 */
static inline instruction_type_t select_cmovpX_given_size(variable_size_t size){
	switch(size){
		case WORD:
			return CMOVPW;
		case DOUBLE_WORD:
			return CMOVPL;
		case QUAD_WORD:
			return CMOVPQ;
		default: {
			trigger_ice_panic("Invalid cmovpX size requested");
			return NO_INSTRUCTION_SELECTED;
		}
	}
}


/**
 * Conditional moves that derive from floating point comparisons will need special attention
 * compared to the ones that do not. For one, we need to account for cases where we have NaN
 * as one of the operands. This should always lead us to the *logical* false assignee being
 * returned by the conditional move. However, due to the way that some of our conditional
 * moves come from inverse branches, sometimes the physical if assignee is actually the logical
 * else assignee. We will as such need to generate different instruction patterns for different
 * conditional move types based on whether or not they are inverse branches. More detail can
 * be found in the examples given in each of the move type handlers
 *
 * NOTE: This function returns a pointer to the very last instruction that it has produced
 */
static instruction_t* handle_conditional_move_with_float_parity_consideration(instruction_t* conditional_move){
	/**
	 * Cache the destination type & assignee for needed comparisons
	 */
	three_addr_var_t* destination_variable = conditional_move->operands.oir.assignee;
	generic_type_t* destination_type = destination_variable->type;

	/**
	 * We know that the if assignee will always be a variable so we can extract it now
	 */
	three_addr_var_t* if_operand = conditional_move->operands.oir.operand1;
	variable_size_t destination_size = get_type_size(destination_type);

	/**
	 * If the if-assignee requires a converting move, now is the time for us to insert
	 * it. These do not set condition codes so we should be good here
	 */
	if(is_converting_move_required(destination_type, if_operand->type) == TRUE){
		if_operand = create_and_insert_converting_move_instruction(conditional_move, if_operand, destination_type);
	}

	/**
	 * If we have a destination that is a byte, that will actually not work for converting
	 * moves because x86 does not support it. We will force these movements to be word
	 * sized by forcing all of the operands to be word sized for now
	 */
	if(destination_size == BYTE){
		/**
		 * First copy all variables whole
		 */
		destination_variable = emit_var_copy(destination_variable);
		if_operand = emit_var_copy(if_operand);

		/**
		 * Then bump all of the copied operands to be word size
		 */
		destination_variable->type = i16;
		destination_variable->variable_size = WORD;
		if_operand->type = i16;
		if_operand->variable_size = WORD;

		/**
		 * Revise this so that the selector is accurate
		 */
		destination_size = WORD;
	}

	/**
	 * If we have a second operand, then we'll check for conditional moves if required. We'll
	 * also check to see if we need to adjust the variable size as byte sized variables aren't
	 * used in conditional moves. If it's a constant then we'll just extract the constant value
	 */
	operand_value_t else_operand;
	if(conditional_move->operands.oir.operand2 != NULL){
		/**
		 * Extract it and emit any conditional moves if they are required
		 */
		three_addr_var_t* else_assignee = conditional_move->operands.oir.operand2;
		if(is_converting_move_required(destination_type, else_assignee->type) == TRUE){
			else_assignee = create_and_insert_converting_move_instruction(conditional_move, else_assignee, destination_type);
		}

		else_operand.type = OPERAND_TYPE_VAR;
		else_operand.value.variable_value = else_assignee;

	/**
	 * Extract and store the constant operand
	 */
	} else {
		else_operand.type = OPERAND_TYPE_CONST;
		else_operand.value.constant_value = conditional_move->operands.oir.constant_operand;
	}

	/**
	 * Based on the movement type *AND* whether or not we're dealing
	 * with an inverse branch, we'll emit parity checks as appropriate.
	 * The inner workings of this are detailed inside of each option
	 */
	conditional_movement_type_t movement_type = conditional_move->movement_type;
	branch_category_t branch_category = conditional_move->branch_info.branch_category;
	switch(movement_type){
		/**
		 * For a MOVE_G/MOVE_A(they're the same for floats), we *WILL* have different
		 * processing based on whether or not the branch is normal or inverted
		 */
		case MOVE_A:
		case MOVE_G: {
			/**
			 * If we have a non-inverted structure, a NaN(which is always false) should lead to us
			 * loading in the else-assignee. Since the cmovaX instruction checks to see if CF == 0, and
			 * the NaN will set CF = 1, this naturally excludes NaNs from the true condition
			 * 
			 * a > b:
			 * movl else value, final_assignee
			 * cmoval if_value, final_assignee
			 *
			 * Condition(to add phyiscal if assignee): CF == 0 && ZF == 0
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				/**
				 * First emit the appropriate move to else
				 */
				instruction_t* move_else;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR:
						move_else = emit_move_instruction(emit_var_copy(destination_variable), else_operand.value.variable_value);
						break;
					case OPERAND_TYPE_CONST:
						move_else = emit_constant_move_instruction(emit_var_copy(destination_variable), else_operand.value.constant_value);
						break;
				}

				/**
				 * Then the needed move to if
				 */
				instruction_t* cmov_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						if_operand,
																						conditional_move->relies_on,
																						select_cmovaX_given_size(destination_size));
				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmov_to_if, conditional_move);
				delete_statement(conditional_move);
				return cmov_to_if;
			
			/**
			 * Otherwise, we have an inverted structure. This means that the logical false
			 * value is in reality the if value. This means that in the event of a parity, we'll
			 * want to assign the if assignee over. We'll achieve this by adding a parity move
			 * before the cmoval
			 *
			 * a <= b(that has been inverted):
			 * movl else value, final_assignee
			 * cmovpl if_value, final_assignee <-- accounts for NaN's going to logical else
			 * cmoval if_value, final_assignee <-- all other cases
			 *
			 * Condition(to add physical if assignee): PF == 1 || (CF == 0 && ZF == 0)
			 */
			} else {
				/**
				 * First emit the appropriate move to else
				 */
				instruction_t* move_else;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR:
						move_else = emit_move_instruction(emit_var_copy(destination_variable), else_operand.value.variable_value);
						break;
					case OPERAND_TYPE_CONST:
						move_else = emit_constant_move_instruction(emit_var_copy(destination_variable), else_operand.value.constant_value);
						break;
				}

				/**
				 * Then the first parity move to if
				 */
				instruction_t* cmovp_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						 if_operand,
																						 conditional_move->relies_on,
																						 select_cmovpX_given_size(destination_size));

				/**
				 * Then the actual above move to if
				 */
				instruction_t* cmova_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						if_operand,
																						conditional_move->relies_on,
																						select_cmovaX_given_size(destination_size));
				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmovp_to_if, conditional_move);
				insert_instruction_before_given(cmova_to_if, conditional_move);
				delete_statement(conditional_move);
				return cmova_to_if;
			}
		}

		/**
		 * For a MOVE_GE/MOVE_AE(they're the same for floats), we *WILL* have different
		 * processing based on whether or not the branch is normal or inverted
		 */
		case MOVE_AE:
		case MOVE_GE: {
			/**
			 * If we have a non-inverted structure, a NaN(which is always false) should lead to us
			 * loading in the else-assignee. Since the cmovaeX instruction checks to see if CF == 0, and
			 * the NaN will set CF = 1, this naturally excludes NaNs from the true condition
			 * 
			 * a >= b:
			 * movl else value, final_assignee
			 * cmovael if_value, final_assignee
			 *
			 * Condition(to add phyiscal if assignee): CF == 0
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				/**
				 * First emit the appropriate move to else
				 */
				instruction_t* move_else;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR:
						move_else = emit_move_instruction(emit_var_copy(destination_variable), else_operand.value.variable_value);
						break;
					case OPERAND_TYPE_CONST:
						move_else = emit_constant_move_instruction(emit_var_copy(destination_variable), else_operand.value.constant_value);
						break;
				}

				/**
				 * Then the conditional needed move to if
				 */
				instruction_t* cmovae_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						 if_operand,
																						 conditional_move->relies_on,
																						 select_cmovaeX_given_size(destination_size));
				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmovae_to_if, conditional_move);
				delete_statement(conditional_move);
				return cmovae_to_if;

			/**
			 * If we have an inverted structure, a NaN(which is always false) should lead us to loading
			 * the if assignee(logical else). Since the cmoveaX only checks for CF=0, we would incorrectly
			 * go the else-assignee on a NaN. To resolve this, we'll add a move if parity to
			 * overwrite with the if assignee that will account for this
			 *
			 * a < b(inverted):
			 * movl else value, final_assignee
			 * cmovpl if_value, final_assignee <-- accounts for NaN's going to physical if
			 * cmovael if_value, final_assignee <-- accounts for all above/equal case
			 *
			 * Condition(to add phyiscal if assignee): CF == 0 || PF == 1
			 */
			} else {
				/**
				 * First emit the appropriate move to else
				 */
				instruction_t* move_else;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR:
						move_else = emit_move_instruction(emit_var_copy(destination_variable), else_operand.value.variable_value);
						break;
					case OPERAND_TYPE_CONST:
						move_else = emit_constant_move_instruction(emit_var_copy(destination_variable), else_operand.value.constant_value);
						break;
				}

				/**
				 * First we'll have the conditional move if parity to if
				 */
				instruction_t* cmovp_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						 if_operand,
																						 conditional_move->relies_on,
																						 select_cmovpX_given_size(destination_size));

				/**
				 * Then the conditional move if above or equal to if
				 */
				instruction_t* cmovae_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						if_operand,
																						conditional_move->relies_on,
																						select_cmovaeX_given_size(destination_size));
				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmovp_to_if, conditional_move);
				insert_instruction_before_given(cmovae_to_if, conditional_move);
				delete_statement(conditional_move);
				return cmovae_to_if;
			}
		}

		/**
		 * MOVE_L/MOVE_B(they're the same for floats) will be generated differently based on whether or not
		 * we have an inverse branch to guarantee that NaN always goes to the logical else
		 */
		case MOVE_L:
		case MOVE_B: {
			/**
			 * If we have a non-inverted structure, a NaN(which is always false) should lead to us
			 * loading in the else-assignee. Since the cmovbX instruction checks to see if CF == 1, and
			 * the NaN will set CF = 1, this means that we need to account for NaNs inside of the conditional
			 * move with a final NaN move using the else value
			 * 
			 * a < b:
			 * movl else value, final_assignee
			 * cmovbl if_value, final_assignee <-- first put the if value in
			 * cmovpl else_value, final_assignee <-- if there is parity overwrite with the else
			 *
			 * Condition(to add physical if assignee): PF == 0 && CF == 1
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				/**
				 * This is a special case - since we're using the else value twice, if it is a constant
				 * we are going to emit a constant assignment here to begin with
				 */
				three_addr_var_t* else_value = NULL;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR: {
						else_value = else_operand.value.variable_value;
						break;
					}

					case OPERAND_TYPE_CONST: {
						else_value = emit_temp_var(destination_type);
						instruction_t* else_move = emit_constant_move_instruction(else_value, else_operand.value.constant_value);
						insert_instruction_before_given(else_move, conditional_move);
						break;
					}
				}

				/**
				 * Now we can emit the starting move from else
				 */
				instruction_t* move_else = emit_move_instruction(emit_var_copy(destination_variable), else_value);

				/**
				 * Then the conditional move to if when below
				 */
				instruction_t* cmovb_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						 if_operand,
																						 conditional_move->relies_on,
																						 select_cmovbX_given_size(destination_size));
				/**
				 * Now emit the conditional move to else when the parity is set
				 */
				instruction_t* cmovp_to_else = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																							else_value,
																							conditional_move->relies_on,
																							select_cmovpX_given_size(destination_size));

				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmovb_to_if, conditional_move);
				insert_instruction_before_given(cmovp_to_else, conditional_move);
				delete_statement(conditional_move);
				return cmovp_to_else;

			/**
			 * If we have an inverted structure, a NaN(which is always false) should lead to us
			 * loading in the if-assignee(logical else). To accommodate this, we'll add a conditional
			 * move to the if assignee in the event that the parity flag is set to overwrite using the
			 * if value
			 * 
			 * a >= b(inverted):
			 * movl else value, final_assignee
			 * cmovbl if_value, final_assignee <-- first put the if value in
			 * cmovpl if_value, final_assignee <-- parity would also cause the if value to load
			 *
			 * Condition(to add physical if assignee): PF == 1 || CF == 1
			 */
			} else {
				/**
				 * First emit the appropriate move to else
				 */
				instruction_t* move_else;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR:
						move_else = emit_move_instruction(emit_var_copy(destination_variable), else_operand.value.variable_value);
						break;
					case OPERAND_TYPE_CONST:
						move_else = emit_constant_move_instruction(emit_var_copy(destination_variable), else_operand.value.constant_value);
						break;
				}

				/**
				 * First we'll have the conditional move if below to if
				 */
				instruction_t* cmovb_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						 if_operand,
																						 conditional_move->relies_on,
																						 select_cmovbX_given_size(destination_size));
				/**
				 * Then the conditional move if parity to if
				 */
				instruction_t* cmovp_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						if_operand,
																						conditional_move->relies_on,
																						select_cmovpX_given_size(destination_size));
				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmovb_to_if, conditional_move);
				insert_instruction_before_given(cmovp_to_if, conditional_move);
				delete_statement(conditional_move);
				return cmovp_to_if;
			}
		}

		/**
		 * MOVE_LE/MOVE_BE(they're the same for floats) will be generated differently based on whether or not
		 * we have an inverse branch to guarantee that NaN always goes to the logical else
		 */
		case MOVE_BE:
		case MOVE_LE: {
			/**
			 * If we have a non-inverted structure, a NaN(which is always false) should lead to us
			 * loading in the else-assignee. Since the cmovbeX instruction checks to see if CF == 1, and
			 * the NaN will set CF = 1, this means that we need to account for NaNs inside of the conditional
			 * move with a final NaN move using the else value
			 * 
			 * a <= b:
			 * movl else value, final_assignee
			 * cmovbel if_value, final_assignee <-- first put the if value in
			 * cmovpl else_value, final_assignee <-- if there is parity overwrite with the else
			 *
			 * Condition(to add physical if assignee): PF == 0 && (CF == 1 || ZF == 1)
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				/**
				 * This is a special case - since we're using the else value twice, if it is a constant
				 * we are going to emit a constant assignment here to begin with
				 */
				three_addr_var_t* else_value = NULL;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR: {
						else_value = else_operand.value.variable_value;
						break;
					}

					case OPERAND_TYPE_CONST: {
						else_value = emit_temp_var(destination_type);
						instruction_t* else_move = emit_constant_move_instruction(else_value, else_operand.value.constant_value);
						insert_instruction_before_given(else_move, conditional_move);
						break;
					}
				}

				/**
				 * Now we can emit the starting move from else
				 */
				instruction_t* move_else = emit_move_instruction(emit_var_copy(destination_variable), else_value);

				/**
				 * Then the conditional move to if when below or equal
				 */
				instruction_t* cmovbe_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						 if_operand,
																						 conditional_move->relies_on,
																						 select_cmovbeX_given_size(destination_size));
				/**
				 * Now emit the conditional move to else when the parity is set
				 */
				instruction_t* cmovp_to_else = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																							else_value,
																							conditional_move->relies_on,
																							select_cmovpX_given_size(destination_size));

				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmovbe_to_if, conditional_move);
				insert_instruction_before_given(cmovp_to_else, conditional_move);
				delete_statement(conditional_move);
				return cmovp_to_else;

			/**
			 * If we have an inverted structure, a NaN(which is always false) should lead to us
			 * loading in the if-assignee(logical else). To accommodate this, we'll add a conditional
			 * move to the if assignee in the event that the parity flag is set to overwrite using the
			 * value already in there
			 * 
			 * a > b(inverted):
			 * movl else value, final_assignee
			 * cmovbel if_value, final_assignee <-- first put the if value in
			 * cmovpl if_value, final_assignee <-- parity would also cause the if value to load
			 *
			 * Condition(to add physical if assignee): PF == 1 || (CF == 1 || ZF == 1)
			 */
			} else {
				/**
				 * First emit the appropriate move to else
				 */
				instruction_t* move_else;
				switch(else_operand.type){
					case OPERAND_TYPE_VAR:
						move_else = emit_move_instruction(emit_var_copy(destination_variable), else_operand.value.variable_value);
						break;
					case OPERAND_TYPE_CONST:
						move_else = emit_constant_move_instruction(emit_var_copy(destination_variable), else_operand.value.constant_value);
						break;
				}

				/**
				 * First we'll have the conditional move if below to if
				 */
				instruction_t* cmovbe_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						 if_operand,
																						 conditional_move->relies_on,
																						 select_cmovbeX_given_size(destination_size));
				/**
				 * Then the conditional move if parity to if
				 */
				instruction_t* cmovp_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						if_operand,
																						conditional_move->relies_on,
																						select_cmovpX_given_size(destination_size));
				/**
				 * Insert everything before the old conditional move, then scrap the conditional move
				 * and return the last instruction we added
				 */
				insert_instruction_before_given(move_else, conditional_move);
				insert_instruction_before_given(cmovbe_to_if, conditional_move);
				insert_instruction_before_given(cmovp_to_if, conditional_move);
				delete_statement(conditional_move);
				return cmovp_to_if;
			}
		}

		/**
		 * For not equals or not zero moves, we do need to do parity checking because we consider
		 * a NaN to never be equal with anything else. In Ollie, NaN != <anything>, so if the parity
		 * flag is set we'll need to use the if assignee. If the zero flag is not set, we'll also
		 * need to add the if assignee. We do not need any special consideration for inverse moves
		 * in this case because there is no "hidden" false path behavior as with the other move
		 * types
		 *
		 * a != b:
		 * movl else value, final_assignee
		 * cmovnel if_value, final_assignee <-- first put the if value in if the zero flag is unset
		 * cmovpl if_value, final_assignee <-- parity should also cause the if value to load
		 *
		 * Condition(to add physical if assignee): PF == 1 || ZF == 0
		 */
		case MOVE_NE:
		case MOVE_NZ: {
			/**
			 * First emit the appropriate move to else
			 */
			instruction_t* move_else;
			switch(else_operand.type){
				case OPERAND_TYPE_VAR:
					move_else = emit_move_instruction(emit_var_copy(destination_variable), else_operand.value.variable_value);
					break;
				case OPERAND_TYPE_CONST:
					move_else = emit_constant_move_instruction(emit_var_copy(destination_variable), else_operand.value.constant_value);
					break;
			}

			/**
			 * First we'll have the conditional move if not equal to if
			 */
			instruction_t* cmovne_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																					 if_operand,
																					 conditional_move->relies_on,
																					 select_cmovneX_given_size(destination_size));
			/**
			 * Then the conditional move if parity to if
			 */
			instruction_t* cmovp_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																					if_operand,
																					conditional_move->relies_on,
																					select_cmovpX_given_size(destination_size));
			/**
			 * Insert everything before the old conditional move, then scrap the conditional move
			 * and return the last instruction we added
			 */
			insert_instruction_before_given(move_else, conditional_move);
			insert_instruction_before_given(cmovne_to_if, conditional_move);
			insert_instruction_before_given(cmovp_to_if, conditional_move);
			delete_statement(conditional_move);
			return cmovp_to_if;
		}

		/**
		 * For equals or zero moves, we do need to do parity checking because we consider
		 * a NaN to never be equal with anything else. In Ollie, NaN != <anything>, so if the parity
		 * flag is set we'll need to use the else assignee. If the zero flag is set, we'll also
		 * need to add the if assignee. We do not need any special consideration for inverse moves
		 * in this case because there is no "hidden" false path behavior as with the other move
		 * types
		 *
		 * a == b:
		 * movl else value, final_assignee
		 * cmovel if_value, final_assignee <-- first put the if value in if the zero flag is set
		 * cmovpl else_value, final_assignee <-- parity flag should cause us to overwrite with the else value
		 *
		 * Condition(to add physical if assignee): PF == 0 && ZF == 1
		 */
		case MOVE_E:
		case MOVE_Z: {
			/**
			 * This is a special case - since we're using the else value twice, if it is a constant
			 * we are going to emit a constant assignment here to begin with
			 */
			three_addr_var_t* else_value = NULL;
			switch(else_operand.type){
				case OPERAND_TYPE_VAR: {
					else_value = else_operand.value.variable_value;
					break;
				}

				case OPERAND_TYPE_CONST: {
					else_value = emit_temp_var(destination_type);
					instruction_t* else_move = emit_constant_move_instruction(else_value, else_operand.value.constant_value);
					insert_instruction_before_given(else_move, conditional_move);
					break;
				}
			}

			/**
			 * Now we can emit the starting move from else
			 */
			instruction_t* move_else = emit_move_instruction(emit_var_copy(destination_variable), else_value);

			/**
			 * Then the conditional move to if when equal
			 */
			instruction_t* cmovee_to_if = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																					 if_operand,
																					 conditional_move->relies_on,
																					 select_cmoveX_given_size(destination_size));
			/**
			 * Now emit the conditional move to else when the parity is set
			 */
			instruction_t* cmovp_to_else = emit_conditional_move_instruction_directly(emit_var_copy(destination_variable),
																						else_value,
																						conditional_move->relies_on,
																						select_cmovpX_given_size(destination_size));

			/**
			 * Insert everything before the old conditional move, then scrap the conditional move
			 * and return the last instruction we added
			 */
			insert_instruction_before_given(move_else, conditional_move);
			insert_instruction_before_given(cmovee_to_if, conditional_move);
			insert_instruction_before_given(cmovp_to_else, conditional_move);
			delete_statement(conditional_move);
			return cmovp_to_else;
		}

		/**
		 * Anything else is an invalid conditional move and will cause a panic
		 */
		default: {
			trigger_ice_panic("Unrecognized conditional movement type detected in float conditional movement lowerer");
			return NULL;
		}
	}
}


/**
 * Convert a conditional movement statement into the equivalent x86 assembly. This inlined
 * helper splits out into two separate functions that handle processing appropriately based
 * on whether or not the conditional movement statement comes from a floating point comparison
 * or not. Conditional movement statements that come from a floating point comparison
 * need to be handled differetly due to the possibility of NaN operands
 *
 * NOTE: It is assumed that the first instruction in the window is the target statement
 */
static inline void handle_conditional_movement_statement(instruction_window_t* window){
	instruction_t* conditional_move = window->instruction1;

	/**
	 * Split based on whether or not our conditional move operation comes from a floating
	 * point comparison or not. We assume that most of the time it will not
	 */
	if(conditional_move->branch_info.branch_derives_from_float_comparison == FALSE){
		instruction_t* last_statement = handle_conditional_move_without_float_parity_consideration(conditional_move);
		reconstruct_window(window, last_statement);
	} else {
		instruction_t* last_statement = handle_conditional_move_with_float_parity_consideration(conditional_move);
		reconstruct_window(window, last_statement);
	}
}


/**
 * Create and insert a converting move operation where the destination's type is the desired type. This handles all of the overhead of creating,
 * finding the converting moves, and inserting
 */
static inline three_addr_var_t* create_and_insert_converting_move_instruction(instruction_t* after_instruction, three_addr_var_t* source, generic_type_t* destination_type){
	//The conversion instruction, if we need one
	instruction_t* converting_move;
	//For byte/short to float/double
	three_addr_var_t* type_adjusted_source;

	/**
	 * Is the desired type a 64 bit integer *and* the source type a U32 or I32? If this is the case, then 
	 * movzx functions are actually invalid because x86 processors operating in 64 bit mode automatically
	 * zero pad when 32 bit moves happen
	 */
	if(is_type_unsigned_64_bit(destination_type) == TRUE){
		if(is_type_32_bit_int(source->type) == TRUE){
			//Emit a variable copy of the source
			source = emit_var_copy(source);

			//Reassign it's type to be the desired type
			source->type = destination_type;

			//Select the size appropriately after the type is reassigned
			source->variable_size = get_type_size(source->type);

			//We don't need to go on here, we've already done the work that we
			//need to
			return source;
		}

	/**
	 * If we have a case where we are trying to move an 8/16 bit
	 * value into an f32/f64 value, unfortunately no x86-64 instructions
	 * exist to do that conversion. Instead, we'll need to first convert
	 * this value into a 32 bit integer, and then convert that into
	 * a floating point value
	 */
	} else if(is_type_floating_point(destination_type) == TRUE){
		switch(source->type->basic_type_token){
			//Signed values, we will use an i32
			case CHAR:
			case I8:
			case I16:
				//Move the old value into an i32 slot
				type_adjusted_source = emit_temp_var(i32);
				converting_move = emit_move_instruction(type_adjusted_source, source);

				//This goes before our given instruction
				insert_instruction_before_given(converting_move, after_instruction);

				//Our real op1 is now where this one came from
				source = converting_move->operands.x86.destination_register;

				break;

			//Unsigned values, we'll use a u32
			case U8:
			case U16:
				//Move the old value into a u32 slot
				type_adjusted_source = emit_temp_var(u32);
				converting_move = emit_move_instruction(type_adjusted_source, source);

				//This goes before our given instruction
				insert_instruction_before_given(converting_move, after_instruction);

				//Our real op1 is now where this one came from
				source = converting_move->operands.x86.destination_register;

				break;

			//Everything else do nothing
			default:
				break;
		}

	}

	//We have a temp var based on the destination type
	three_addr_var_t* destination_variable = emit_temp_var(destination_type);

	//Let the helper emit this entirely
	instruction_t* move_instruction = emit_move_instruction(destination_variable, source);

	//Put it in where we want in the CFG
	insert_instruction_before_given(move_instruction, after_instruction);

	/**
	 * For floating point destinations after conversion, we need to completely "0" out the destination
	 * register before the conversion. We will check this here and insert it only if need be
	 */
	if(is_integer_to_sse_conversion_instruction(move_instruction->instruction_type) == TRUE){
		//We need to completely zero out the destination register here, so we will emit a pxor to do
		//just that
		instruction_t* pxor_instruction = emit_sse_register_clear_instruction(destination_variable);

		//Get this in right before the move instruction
		insert_instruction_before_given(pxor_instruction, move_instruction);
	}

	//Give back what the final assignee is
	return destination_variable;
}


/**
 * For floating point destinations after conversion, we need to completely "0" out the destination
 * register before the conversion. We will check this here and insert it only if need be
 */
static inline void insert_pxor_clear_if_needed(instruction_t* move_instruction){
	if(is_integer_to_sse_conversion_instruction(move_instruction->instruction_type) == TRUE){
		/**
		 * We need to completely zero out the destination register here, so we will emit a pxor to do
		 * just that. The destination register is our final output
		 */
		instruction_t* pxor_instruction = emit_sse_register_clear_instruction(move_instruction->operands.x86.destination_register);

		//Get this in right before the move instruction
		insert_instruction_before_given(pxor_instruction, move_instruction);
	}
}

/**
 * Emit a conversion instruction for division preparation
 *
 * We use this during the process of emitting division instructions
 *
 * NOTE: This is only needed for signed division
 */
static instruction_t* emit_conversion_instruction(three_addr_var_t* converted){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//We'll need the size to select the appropriate instruction
	variable_size_t size = get_type_size(converted->type);

	switch(size){
		case QUAD_WORD:
			instruction->instruction_type = CQTO;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = CLTD;
			break;
		case WORD:
			instruction->instruction_type = CWTL;
			break;
		case BYTE:
			instruction->instruction_type = CBTW;
			break;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in conversion instruction\n");
			exit(1);
	}

	//The source register is the so-called "converted" register. In reality,
	//this will always be %rax or a lower bit field in it
	instruction->operands.x86.source_register1 = converted;

	//There are 2 destinations here, it will always take the value in %rax and convert it to %rdx:%rax
	instruction->operands.x86.destination_register = emit_temp_var(converted->type);
	instruction->operands.x86.destination_register2 = emit_temp_var(converted->type);

	//There are actually 2 destination registers here. They occupy RDX:RAX respectively

	//And now we'll give it back
	return instruction;
}


/**
 * Emit a sete instruction
 *
 * The sete instruction is used on a byte
 */
static inline instruction_t* emit_sete_instruction(three_addr_var_t* destination){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//And we'll set the class
	instruction->instruction_type = SETE;

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;

	//And now we'll give it back
	return instruction;
}


/**
 * Emit a setne instruction
 *
 * The setne instruction is used on a byte. We have a "relies_on" field to tell the instruction
 * scheduler what this setne relies on in the future, but this op1 is never actually displayed/printed,
 * it is just for tracking
 */
static inline instruction_t* emit_setne_instruction(three_addr_var_t* destination, three_addr_var_t* relies_on){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//And we'll set the class
	instruction->instruction_type = SETNE;

	/**
	 * We store what this instruction relies on in it's op1 value. This is necessary for scheduling reasons,
	 * but it is completely ignored at the selector level
	 */
	instruction->relies_on = relies_on;

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;

	//And now we'll give it back
	return instruction;
}


/**
 * Emit a setnp instruction
 *
 * The setne instruction is used on a byte. We have a "relies_on" field to tell the instruction
 * scheduler what this setne relies on in the future, but this op1 is never actually displayed/printed,
 * it is just for tracking
 */
static inline instruction_t* emit_setnp_instruction(three_addr_var_t* destination, three_addr_var_t* relies_on){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//And we'll set the class
	instruction->instruction_type = SETNP;

	/**
	 * We store what this instruction relies on in it's op1 value. This is necessary for scheduling reasons,
	 * but it is completely ignored at the selector level
	 */
	instruction->relies_on = relies_on;

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;

	//And now we'll give it back
	return instruction;
}


/**
 * Emit a setp instruction
 *
 * The setp instruction is used on a byte. We have a "relies_on" field to tell the instruction
 * scheduler what this setne relies on in the future, but this op1 is never actually displayed/printed,
 * it is just for tracking
 */
static inline instruction_t* emit_setp_instruction(three_addr_var_t* destination, three_addr_var_t* relies_on){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//And we'll set the class
	instruction->instruction_type = SETP;

	/**
	 * We store what this instruction relies on in it's op1 value. This is necessary for scheduling reasons,
	 * but it is completely ignored at the selector level
	 */
	instruction->relies_on = relies_on;

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;

	//And now we'll give it back
	return instruction;
}


/**
 * Emit an ANDx instruction
 */
static inline instruction_t* emit_and_instruction(three_addr_var_t* destination, three_addr_var_t* source){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//We'll need the size of the variable
	variable_size_t size = get_type_size(destination->type);

	switch(size){
		case QUAD_WORD:	
			instruction->instruction_type = ANDQ;
			break;
		case DOUBLE_WORD:	
			instruction->instruction_type = ANDL;
			break;
		case WORD:	
			instruction->instruction_type = ANDW;
			break;
		case BYTE:	
			instruction->instruction_type = ANDB;
			break;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in and instruction\n");
			exit(1);
	}

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;
	instruction->operands.x86.source_register1 = source;

	//And now we'll give it back
	return instruction;
}


/**
 * Emit an ANDx instruction with a constant operand
 */
static inline instruction_t* emit_and_with_constant_source_instruction(three_addr_var_t* destination, three_addr_const_t* constant_source){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//We'll need the size of the variable
	variable_size_t size = get_type_size(destination->type);

	switch(size){
		case QUAD_WORD:	
			instruction->instruction_type = ANDQ;
			break;
		case DOUBLE_WORD:	
			instruction->instruction_type = ANDL;
			break;
		case WORD:	
			instruction->instruction_type = ANDW;
			break;
		case BYTE:	
			instruction->instruction_type = ANDB;
			break;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in and instruction\n");
			exit(1);
	}

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;
	instruction->operands.x86.source_immediate = constant_source;

	//And now we'll give it back
	return instruction;
}


/**
 * Emit an ORx instruction
 */
static instruction_t* emit_or_instruction(three_addr_var_t* destination, three_addr_var_t* source){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//We'll need the size of the variable
	variable_size_t size = get_type_size(destination->type);

	switch(size){
		case QUAD_WORD:	
			instruction->instruction_type = ORQ;
			break;
		case DOUBLE_WORD:	
			instruction->instruction_type = ORL;
			break;
		case WORD:	
			instruction->instruction_type = ORW;
			break;
		case BYTE:	
			instruction->instruction_type = ORB;
			break;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in or instruction\n");
			exit(1);
	}

	//Finally we set the destination
	instruction->operands.x86.destination_register = destination;
	instruction->operands.x86.source_register1 = source;

	//And now we'll give it back
	return instruction;
}


/**
 * Emit a divX or idivX instruction
 *
 * Division instructions have no destination that need be written out. They only have two sources - a direct
 * source and an implicit source
 *
 * NOTE: THE IMPLICIT SOURCE(DIVIDEND) IS ALWAYS IN SOURCE REGISTER 1
 */
static instruction_t* emit_div_instruction(generic_type_t* destination_type, three_addr_var_t* divisor, three_addr_var_t* dividend, three_addr_var_t* higher_order_dividend_bits, u_int8_t is_signed){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	variable_size_t size = get_type_size(destination_type);

	//Now we'll decide this based on size and signedness
	switch (size) {
		case BYTE:
			if(is_signed == TRUE){
				instruction->instruction_type = IDIVB;
			} else {
				instruction->instruction_type = DIVB;
			}
			break;

		case WORD:
			if(is_signed == TRUE){
				instruction->instruction_type = IDIVW;
			} else {
				instruction->instruction_type = DIVW;
			}
			break;

		case DOUBLE_WORD:
			if(is_signed == TRUE){
				instruction->instruction_type = IDIVL;
			} else {
				instruction->instruction_type = DIVL;
			}
			break;

		case QUAD_WORD:
			if(is_signed == TRUE){
				instruction->instruction_type = IDIVQ;
			} else {
				instruction->instruction_type = DIVQ;
			}
			break;

		//Should never reach this
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in division instrution\n");
			exit(1);
	}

	//Dividend is always the implicit source(%rax)
	instruction->operands.x86.source_register1 = dividend;
	//Higher order dividend bits is used for overflow(higher order bits(%rdx))
	instruction->operands.x86.higher_order_dividend_bits = higher_order_dividend_bits;
	//The divisor is what will actually show up on the instruction
	instruction->operands.x86.source_register2 = divisor;

	//Quotient register
	instruction->operands.x86.destination_register = emit_temp_var(destination_type);
	//Remainder register
	instruction->operands.x86.destination_register2 = emit_temp_var(destination_type);

	//And now we'll give it back
	return instruction;
}


/**
 * A very simple helper function that selects the right lea instruction based
 * solely on variable size. Done to avoid code duplication
 */
static inline instruction_type_t select_lea_instruction(variable_size_t size){
	switch(size){
		case WORD:
			return LEAW;
		case DOUBLE_WORD:
			return LEAL;
		case QUAD_WORD:
			return LEAQ;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in lea instruction\n");
			exit(1);
	}
}

/**
 * Is a type size valid for the addition to lea optimization? Not all types are so this
 * is an important check to make
 */
static inline u_int8_t is_type_valid_for_addition_to_lea_conversion(variable_size_t size){
	switch(size){
		case DOUBLE_WORD:
		case QUAD_WORD:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * A very simple helper function that selects the right add instruction based
 * solely on variable size. Done to avoid code duplication
 */
static inline instruction_type_t select_sub_instruction(variable_size_t size){
	//Go based on size
	switch(size){
		case BYTE:
			return SUBB;
		case WORD:
			return SUBW;
		case DOUBLE_WORD:
			return SUBL;
		case QUAD_WORD:
			return SUBQ;
		case SINGLE_PRECISION:
			return SUBSS;
		case DOUBLE_PRECISION:
			return SUBSD;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in subtraction instruction\n");
			exit(1);
	}
}


/**
 * A very simple helper function that selects the right add instruction based
 * solely on variable size. Done to avoid code duplication
 */
static inline instruction_type_t select_cmp_instruction(variable_size_t size){
	//Go based on size
	switch(size){
		case BYTE:
			return CMPB;
		case WORD:
			return CMPW;
		case DOUBLE_WORD:
			return CMPL;
		case QUAD_WORD:
			return CMPQ;
		case SINGLE_PRECISION:
			return UCOMISS;
		case DOUBLE_PRECISION:
			return UCOMISD;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in cmp instruction\n");
			exit(1);
	}
}


/**
 * Emit a byte copy of a given source variable. This will be used for the left and right shift instructions
 * where the shift amount needed is itself a byte
 */
static three_addr_var_t* emit_byte_copy_of_variable(three_addr_var_t* source){
	//We'll want a direct copy of this variable
	three_addr_var_t* copy = emit_var_copy(source);

	//We'll then want to modify the type and size
	copy->variable_size = BYTE;
	//This one's type will be a u8
	copy->type = u8;

	//Finally give back the copy
	return copy;
}


/**
 * Handle the base address for a given memory movement instruction. This rule does not care
 * whether we are a load or a store, it is completely agnostic. This will handle the
 * base address appropriately and update any/all addressing mode values that it needs
 * to
 */
static inline void handle_base_address_and_addressing_mode_for_instruction(instruction_t* instruction){
	/**
	 * Our instructions store their address operands in different areas based on if we
	 * have the address as a source or destination. This helper will return a pointer
	 * to the operands that we're after
	 */
	addressing_operands_t* operands = get_addressing_operands_for_statement(instruction);

	/**
	 * First standardize everyting by moving it all over into the x86 registers off
	 * the bat. This avoids any confusion/cross lookups and x86 register sections
	 *
	 * We go through a standard Extract-Transform-Load(ETL) process to do this
	 */

	/**
	 * Step 1: Extract all fields(E)
	 */
	three_addr_var_t* address_register1 = operands->address_operand1;
	three_addr_var_t* address_register2 = operands->address_operand2;
	three_addr_var_t* rip_offset_var = operands->rip_offset_var;
	three_addr_const_t* address_offset = operands->address_offset;
	u_int64_t address_multiplier = operands->address_multiplier;

	//Extract the addressing mode
	memory_addressing_mode_t addressing_mode = operands->addressing_mode;

	/**
	 * Step 2: Transform the second address register if a type adjustment is needed(T)
	 *
	 * We are *always* using 64 bit registers for addressing operations in memory movements
	 */
	if(address_register1 != NULL && address_register2 != NULL
		&& is_converting_move_required(u64, address_register2->type) == TRUE){

		//Let the helper emit and insert the move
		address_register2 = create_and_insert_converting_move_instruction(instruction, address_register2, u64);
	}

	/**
	 * Step 3: Load the finalized values into their needed spots on the x86 version 
	 */
	instruction->operands.x86.address_register1 = address_register1;
	instruction->operands.x86.address_register2 = address_register2;
	instruction->operands.x86.rip_offset_var = rip_offset_var;
	instruction->operands.x86.address_offset = address_offset;
	instruction->operands.x86.address_multiplier = address_multiplier;

	/**
	 * Now that everything has been moved over into the x86 region, we need
	 * to now handle the memory address variables that often end up inside
	 * of the base address(address_register1) field. Let's first extract
	 * the values that we have in there to process
	 */
	three_addr_var_t* base_address = address_register1;
	//Remember there is a chance that this is NULL, it's not a guaranteed field
	symtab_variable_record_t* linked_var = base_address->linked_var;

	/**
	 * Go based on the variable type of the base address itself to make determinations
	 */
	switch(base_address->variable_type){
		/**
		 * This is the most common case. When we have a memory address, we are going to need
		 * to handle it differently based on whether or not it's a global variable, and based
		 * on what the stack offset is
		 */
		case VARIABLE_TYPE_MEMORY_ADDRESS:
			/**
			 * Use the linked variable and it's membership if it does exist
			 */
			if(linked_var != NULL){
				switch(linked_var->membership){
					/**
					 * Global or static variable, we will need to load these as rip-relative
					 */
					case GLOBAL_VARIABLE:
					case STATIC_VARIABLE: {
						switch(addressing_mode){
							/**
							 * Going from
							 * 	store (t4) <- 5
							 *
							 * To 
							 * 	store <var>(%rip) <- 5
							 */
							case ADDRESSING_MODE_BASE_ADDRESS_ONLY: {
								//Flip the addressing mode
								addressing_mode = ADDRESSING_MODE_RIP_RELATIVE;

								//Update the two operands
								instruction->operands.x86.rip_offset_var = base_address;
								instruction->operands.x86.address_register1 = instruction_pointer_variable;
								break;
							}

							/**
							 * Going from
							 * 	store 4(t4) <- 5
							 *
							 * To 
							 * 	store 4+<var>(%rip) <- 5
							 */
							case ADDRESSING_MODE_OFFSET_ONLY: {
								addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;

								//Update the two operands
								instruction->operands.x86.rip_offset_var = base_address;
								instruction->operands.x86.address_register1 = instruction_pointer_variable;
								break;
							}

							/**
							 * For every other kind of addressing mode with the rip offset variable, we are actually
							 * unable to combine it into one singular addressing mode value. Instead, we will need to calculate
							 * the rip offset variable beforehand in a lea and then substitute that variable in for the 
							 * base address
							 */
							default: {
								//Emit the rip offset address calculation here
								instruction_t* rip_offset_lea = emit_global_variable_address_calculation_x86(base_address, instruction_pointer_variable, u64, instruction->line_number);

								//Insert this right before our instruction
								insert_instruction_before_given(rip_offset_lea, instruction);

								//The base address now becomes this value
								instruction->operands.x86.address_register1 = rip_offset_lea->operands.x86.destination_register;
								break;
							}
						}
						
						break;
					}

					/**
					 * We have a non global memory address variable. Any/all changes here are going to 
					 * hinge around whether or not there is a present stack offset for us to consider. 
					 * This will only change the addressing mode if we were not using the offset before
					 */
					default: {
						//No matter what the address register is now the stack pointer
						instruction->operands.x86.address_register1 = stack_pointer_variable;

						//Get the stack offset
						int64_t stack_offset = linked_var->stack_region->function_local_base_address;

						/**
						 * Early exit - if we don't have a stack offset to worry
						 * about then bail out now
						 */
						if(stack_offset == 0){
							break;
						}

						/**
						 * If we already use the addressing mode, we're going to need to sum
						 * the offset value with what we've already got. Otherwise, we'll need
						 * to create a fresh offset and update the addressing mode
						 */
						if(does_addressing_mode_use_offset_constant(addressing_mode) == TRUE){
							//Let the helper sum with the existing offset value
							sum_constant_with_raw_int64_value(instruction->operands.x86.address_offset, i64, stack_offset);

						} else {
							//Let's get the offset from this memory address
							three_addr_const_t* offset = emit_direct_integer_or_char_constant(stack_offset, u64);

							//Store the offset in the operands
							instruction->operands.x86.address_offset = offset;

							switch(addressing_mode){
								case ADDRESSING_MODE_BASE_ADDRESS_ONLY:
									addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;
									break;

								case ADDRESSING_MODE_REGISTERS_ONLY:
									addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;
									break;

								case ADDRESSING_MODE_RIP_RELATIVE:
									addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;
									break;

								case ADDRESSING_MODE_REGISTERS_AND_SCALE:
									addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE; 
									break;

								/**
								 * Some invalid case here so we make the compiler panic
								 */
								default:
									fprintf(stderr, "Fatal internal compiler error: invalid addressing mode %s hit\n",
				 							addressing_mode_to_string(addressing_mode));
									exit(1);
							}
						}

						break;
					}
				}

			/**
			 * Otherwise we have a temporary variable. If this is the case then we don't need to
			 * worry about anything regarding global/static vars, we can just emit the region
			 */
			} else {
				//No matter what the address register is now the stack pointer
				instruction->operands.x86.address_register1 = stack_pointer_variable;

				//Get the stack offset
				int64_t stack_offset = base_address->associated_memory_region.stack_region->function_local_base_address;

				/**
				 * Early exit - if we don't have a stack offset to worry
				 * about then bail out now
				 */
				if(stack_offset == 0){
					break;
				}

				/**
				 * If we already use the addressing mode, we're going to need to sum
				 * the offset value with what we've already got. Otherwise, we'll need
				 * to create a fresh offset and update the addressing mode
				 */
				if(does_addressing_mode_use_offset_constant(addressing_mode) == TRUE){
					//Let the helper sum with the existing offset value
					sum_constant_with_raw_int64_value(instruction->operands.x86.address_offset, i64, stack_offset);

				} else {
					//Let's get the offset from this memory address
					three_addr_const_t* offset = emit_direct_integer_or_char_constant(stack_offset, u64);

					//Store the offset in the operands
					instruction->operands.x86.address_offset = offset;

					switch(addressing_mode){
						case ADDRESSING_MODE_BASE_ADDRESS_ONLY:
							addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;
							break;

						case ADDRESSING_MODE_REGISTERS_ONLY:
							addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;
							break;

						case ADDRESSING_MODE_RIP_RELATIVE:
							addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;
							break;

						case ADDRESSING_MODE_REGISTERS_AND_SCALE:
							addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE; 
							break;

						/**
						 * Some invalid case here so we make the compiler panic
						 */
						default:
							fprintf(stderr, "Fatal internal compiler error: invalid addressing mode %s hit\n",
									addressing_mode_to_string(addressing_mode));
							exit(1);
					}
				}
			}

			break;

		/**
		 * A parameter address is a different type entirely. This will never be a global var
		 * and it will never be 0. We need to emit a special kind of constant here to represent
		 * what this is
		 */
		case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS: {
			//No matter what this always becomes the stack pointer variable
			instruction->operands.x86.address_register1 = stack_pointer_variable;

			//We need a special stack passed parameter offset for this
			three_addr_const_t* stack_passed_parameter_offset = emit_stack_passed_parameter_offset_constant(base_address->associated_memory_region.stack_region, u64);

			/**
			 * If we already use the addressing mode, we're going to need to sum
			 * the offset value with what we've already got. Otherwise, we'll need
			 * to create a fresh offset and update the addressing mode
			 */
			if(does_addressing_mode_use_offset_constant(addressing_mode) == TRUE){
				//Add the two constants, store the result in the paraemeter constant
				add_constants(stack_passed_parameter_offset, instruction->operands.x86.address_offset);

				//Replace the old offset with this new one
				instruction->operands.x86.address_offset = stack_passed_parameter_offset;

			} else {
				//Update the offset in here
				instruction->operands.x86.address_offset = stack_passed_parameter_offset;

				//Now update the addressing mode to reflect that we have an offset
				switch(addressing_mode){
					case ADDRESSING_MODE_BASE_ADDRESS_ONLY:
						addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;
						break;

					case ADDRESSING_MODE_REGISTERS_ONLY:
						addressing_mode = ADDRESSING_MODE_REGISTERS_AND_OFFSET;
						break;

					case ADDRESSING_MODE_RIP_RELATIVE:
						addressing_mode = ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET;
						break;

					case ADDRESSING_MODE_REGISTERS_AND_SCALE:
						addressing_mode = ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE; 
						break;

					/**
					 * Some invalid case here so we make the compiler panic
					 */
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid addressing mode %s hit\n",
								addressing_mode_to_string(addressing_mode));
						exit(1);
				}
			}

			break;
		}
			
		/**
		 * Nothing to do here. We will keep whatever addressing mode we entered into this instruction with
		 * and simply update the address register from there
		 */
		default:
			break;
	}

	/**
	 * Once we're at the very end, copy over the addressing mode that we've been
	 * updated all through this into the x86 region
	 */
	instruction->operands.x86.addressing_mode = addressing_mode;
}


/**
 * Select the appropriate left shift instruction based on the size and signedness
 */
static inline instruction_type_t select_left_shift_instruction(variable_size_t size, u_int8_t is_signed){
	switch (size) {
		case BYTE:
			if(is_signed == TRUE){
				return SALB;
			} else {
				return SHLB;
			}

		case WORD:
			if(is_signed == TRUE){
				return SALW;
			} else {
				return SHLW;
			}

		case DOUBLE_WORD:
			if(is_signed == TRUE){
				return SALL;
			} else {
				return SHLL;
			}

		default:
			if(is_signed == TRUE){
				return SALQ;
			} else {
				return SHLQ;
			}
	}
}


/**
 * Handle a left shift operation. In doing a left shift, we account
 * for the possibility that we have a signed value
 */
static void handle_left_shift_instruction(instruction_window_t* window){
	//Get the actual left shift
	instruction_t* left_shift_instruction = window->instruction1;

	//Let the helper determine the destination type
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(left_shift_instruction);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	//Is this a signed or unsigned instruction?
	u_int8_t is_signed;

	/**
	 * We have the option to force signedness here. Most of the time
	 * this will not happen, but if it does we will action
	 * it here
	 */
	switch(left_shift_instruction->optional_storage.forced_signedness){
		case FORCED_SIGNEDNESS_DONT_CARE:
			is_signed = is_type_signed(destination_type);
			break;

		case FORCED_SIGNED:
			is_signed = TRUE;
			break;
		
		case FORCED_UNSIGNED:
			is_signed = FALSE;
			break;
	}

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it. We will skip out on op2 because that is going to become
	 * a byte anyway
	 */
	if(is_converting_move_required(destination_type, left_shift_instruction->operands.oir.operand1->type) == TRUE){
		left_shift_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(left_shift_instruction, left_shift_instruction->operands.oir.operand1, destination_type);
	}

	/**
	 * If we have a register operand for our shift amount, we will need to emit a copy at least here to avoid
	 * collisions with other precolored values. This is because the second shift register always goes into 
	 * %rcx, which also happens to be where the 4th GP parameter goes if we're parameter passing. This 
	 * copy instruction allows us to avoid collisions if they would have happened
	 *
	 * The actual final operand is always going to be byte-sized, so once we're done copying we will
	 * replace op2 with a byte sized copy of the copy instruction's destination
	 */
	if(left_shift_instruction->operands.oir.operand2 != NULL){
		//Emit and add the copy instruction
		instruction_t* copy_instruction = emit_move_instruction(emit_temp_var(left_shift_instruction->operands.oir.operand2->type), left_shift_instruction->operands.oir.operand2);
		insert_instruction_before_given(copy_instruction, left_shift_instruction);

		//The copy's destination should just be the byte copy of the copy assignment destination
		left_shift_instruction->operands.oir.operand2 = emit_byte_copy_of_variable(copy_instruction->operands.x86.destination_register);
	}

	//Go ahead and select it now
	left_shift_instruction->instruction_type = select_left_shift_instruction(size, is_signed);

	/**
	 * Now if op1 and the assignee line up, we are good. Otherwise we will
	 * need to make them align and insert some actual instructions
	 */
	if(variables_equal_no_ssa(left_shift_instruction->operands.oir.assignee, left_shift_instruction->operands.oir.operand1) == TRUE){
		//Destination is the assignee
		left_shift_instruction->operands.x86.destination_register = left_shift_instruction->operands.oir.assignee;

		//Assign the source or the source immediate based on which we need
		if(left_shift_instruction->operands.oir.operand2 != NULL){
			left_shift_instruction->operands.x86.source_register1 = left_shift_instruction->operands.oir.operand2;
		} else {
			left_shift_instruction->operands.x86.source_immediate = left_shift_instruction->operands.oir.constant_operand;
		}

		//Rebuild around the subtraction instruction
		reconstruct_window(window, left_shift_instruction);

	/**
	 * If we get to here then we've got something like
	 *  a_0 <- b_1 << 2
	 *
	 *  We'll need to rewrite it like
	 *  t3 <- b1
	 *  t3 <- t3 << 2
	 *  a_0 <- t3
	 */
	} else {

		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(left_shift_instruction->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(left_shift_instruction->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), left_shift_instruction->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, left_shift_instruction);

			//This now is op1
			left_shift_instruction->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		left_shift_instruction->operands.x86.destination_register = left_shift_instruction->operands.oir.operand1;

		//Assign the source or the source immediate based on which we need
		if(left_shift_instruction->operands.oir.operand2 != NULL){
			left_shift_instruction->operands.x86.source_register1 = left_shift_instruction->operands.oir.operand2;
		} else {
			left_shift_instruction->operands.x86.source_immediate = left_shift_instruction->operands.oir.constant_operand;
		}

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(left_shift_instruction->operands.oir.assignee, left_shift_instruction->operands.x86.destination_register);

		//This goes in *after* the left shift 
		insert_instruction_after_given(assignment_instruction, left_shift_instruction);
		
		//Let the helper deal with the pxor clear
		insert_pxor_clear_if_needed(assignment_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Select the appropriate right shift instruction based on the size and signedness
 */
static inline instruction_type_t select_right_shift_instruction(variable_size_t size, u_int8_t is_signed){
	switch (size) {
		case BYTE:
			if(is_signed == TRUE){
				return SARB;
			} else {
				return SHRB;
			}

		case WORD:
			if(is_signed == TRUE){
				return SARW;
			} else {
				return SHRW;
			}

		case DOUBLE_WORD:
			if(is_signed == TRUE){
				return SARL;
			} else {
				return SHRL;
			}

		default:
			if(is_signed == TRUE){
				return SARQ;
			} else {
				return SHRQ;
			}
	}
}


/**
 * Handle a right shift operation. This helper will determine if we
 * need an arithmetic or a logical right shift dependant on the operation
 */
static void handle_right_shift_instruction(instruction_window_t* window){
	//Get the actual right shift
	instruction_t* right_shift_instruction = window->instruction1;

	//Let the helper determine the destination type
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(right_shift_instruction);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	//Is this a signed or unsigned instruction?
	u_int8_t is_signed;

	/**
	 * We have the option to force signedness here. Most of the time
	 * this will not happen, but if it does we will action
	 * it here
	 */
	switch(right_shift_instruction->optional_storage.forced_signedness){
		case FORCED_SIGNEDNESS_DONT_CARE:
			is_signed = is_type_signed(destination_type);
			break;

		case FORCED_SIGNED:
			is_signed = TRUE;
			break;
		
		case FORCED_UNSIGNED:
			is_signed = FALSE;
			break;
	}

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it. We will skip out on op2 because that is going to become
	 * a byte anyway
	 */
	if(is_converting_move_required(destination_type, right_shift_instruction->operands.oir.operand1->type) == TRUE){
		right_shift_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(right_shift_instruction, right_shift_instruction->operands.oir.operand1, destination_type);
	}

	/**
	 * If we have a register operand for our shift amount, we will need to emit a copy at least here to avoid
	 * collisions with other precolored values. This is because the second shift register always goes into 
	 * %rcx, which also happens to be where the 4th GP parameter goes if we're parameter passing. This 
	 * copy instruction allows us to avoid collisions if they would have happened
	 *
	 * The actual final operand is always going to be byte-sized, so once we're done copying we will
	 * replace op2 with a byte sized copy of the copy instruction's destination
	 */
	if(right_shift_instruction->operands.oir.operand2 != NULL){
		//Emit the copy and then insert it before our given
		instruction_t* copy_instruction = emit_move_instruction(emit_temp_var(right_shift_instruction->operands.oir.operand2->type), right_shift_instruction->operands.oir.operand2);
		insert_instruction_before_given(copy_instruction, right_shift_instruction);

		//The actual operand is the byte version of this new copy instruction's assignee
		right_shift_instruction->operands.oir.operand2 = emit_byte_copy_of_variable(copy_instruction->operands.x86.destination_register);
	}

	//Go ahead and select it now
	right_shift_instruction->instruction_type = select_right_shift_instruction(size, is_signed);

	/**
	 * Now if op1 and the assignee line up, we are good. Otherwise we will
	 * need to make them align and insert some actual instructions
	 */
	if(variables_equal_no_ssa(right_shift_instruction->operands.oir.assignee, right_shift_instruction->operands.oir.operand1) == TRUE){
		//Destination is the assignee
		right_shift_instruction->operands.x86.destination_register = right_shift_instruction->operands.oir.assignee;

		//Assign the source or the source immediate based on which we need
		if(right_shift_instruction->operands.oir.operand2 != NULL){
			right_shift_instruction->operands.x86.source_register1 = right_shift_instruction->operands.oir.operand2;
		} else {
			right_shift_instruction->operands.x86.source_immediate = right_shift_instruction->operands.oir.constant_operand;
		}

		//Rebuild around the subtraction instruction
		reconstruct_window(window, right_shift_instruction);

	/**
	 * If we get to here then we've got something like
	 *  a_0 <- b_1 << 2
	 *
	 *  We'll need to rewrite it like
	 *  t3 <- b1
	 *  t3 <- t3 << 2
	 *  a_0 <- t3
	 */
	} else {
		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(right_shift_instruction->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(right_shift_instruction->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), right_shift_instruction->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, right_shift_instruction);

			//This now is op1
			right_shift_instruction->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		right_shift_instruction->operands.x86.destination_register = right_shift_instruction->operands.oir.operand1;

		//Assign the source or the source immediate based on which we need
		if(right_shift_instruction->operands.oir.operand2 != NULL){
			right_shift_instruction->operands.x86.source_register1 = right_shift_instruction->operands.oir.operand2;
		} else {
			right_shift_instruction->operands.x86.source_immediate = right_shift_instruction->operands.oir.constant_operand;
		}

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(right_shift_instruction->operands.oir.assignee, right_shift_instruction->operands.x86.destination_register);

		//This goes in *after* the right shift 
		insert_instruction_after_given(assignment_instruction, right_shift_instruction);

		//Let the helper deal with the pxor clear
		insert_pxor_clear_if_needed(assignment_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Select the appropriate inclusive or instruction based on size
 */
static inline instruction_type_t select_bitwise_inclusive_or_instruction(variable_size_t size){
	switch(size){
		case QUAD_WORD:
			return ORQ;

		case DOUBLE_WORD:
			return ORL;

		case WORD:
			return ORW;

		case BYTE:
			return ORB;

		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in or instruction\n");
			exit(1);
	}
}


/**
 * Handle a bitwise inclusive or operation
 */
static void handle_bitwise_inclusive_or_instruction(instruction_window_t* window){
	//Grab out the first one
	instruction_t* bitwise_or = window->instruction1;

	//The destination type
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(bitwise_or);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, bitwise_or->operands.oir.operand1->type) == TRUE){
		bitwise_or->operands.oir.operand1 = create_and_insert_converting_move_instruction(bitwise_or, bitwise_or->operands.oir.operand1, destination_type);
	}

	/**
	 * What about op2(if we even have op2)
	 */
	if(bitwise_or->operands.oir.operand2 != NULL
		&& is_converting_move_required(destination_type, bitwise_or->operands.oir.operand2->type) == TRUE){
		bitwise_or->operands.oir.operand2 = create_and_insert_converting_move_instruction(bitwise_or, bitwise_or->operands.oir.operand2, destination_type);
	}

	//We are going to be using a bitwise and instruction regardless so let's get it now
	bitwise_or->instruction_type = select_bitwise_inclusive_or_instruction(size);

	/**
	 * If we already have the setup we need where op1 and the assignee are the same variable,
	 * we can just leave the instruction as is. If we do not, then we will need temp assignments
	 * to make all of this work
	 */
	if(variables_equal_no_ssa(bitwise_or->operands.oir.assignee, bitwise_or->operands.oir.operand1) == TRUE){
		//Destination is just the assignee
		bitwise_or->operands.x86.destination_register = bitwise_or->operands.oir.assignee;
		
		/**
		 * Based on the memory access type we'll either deal with the second operand
		 * or kick this over to the addressing mode helper
		 */
		if(bitwise_or->memory_access_type == NO_MEMORY_ACCESS){
			//Assign the source or the source immediate based on which we need
			if(bitwise_or->operands.oir.operand2 != NULL){
				bitwise_or->operands.x86.source_register1 = bitwise_or->operands.oir.operand2;
			} else {
				bitwise_or->operands.x86.source_immediate = bitwise_or->operands.oir.constant_operand;
			}

		} else {
			handle_base_address_and_addressing_mode_for_instruction(bitwise_or);
		}

		//Rebuild around the instruction
		reconstruct_window(window, bitwise_or);

	/**
	 * Otherwise we've got something like:
	 * 	t4 <- t3 & 2
	 *
	 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
	 * 	like
	 * 	
	 * 	t3 <- t3 & 2
	 * 	t4 <- t3
	 */
	} else {
		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(bitwise_or->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(bitwise_or->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), bitwise_or->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, bitwise_or);

			//This now is op1
			bitwise_or->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		bitwise_or->operands.x86.destination_register = bitwise_or->operands.oir.operand1;

		/**
		 * Based on the memory access type we'll either deal with the second operand
		 * or kick this over to the addressing mode helper
		 */
		if(bitwise_or->memory_access_type == NO_MEMORY_ACCESS){
			//Assign the source or the source immediate based on which we need
			if(bitwise_or->operands.oir.operand2 != NULL){
				bitwise_or->operands.x86.source_register1 = bitwise_or->operands.oir.operand2;
			} else {
				bitwise_or->operands.x86.source_immediate = bitwise_or->operands.oir.constant_operand;
			}

		} else {
			handle_base_address_and_addressing_mode_for_instruction(bitwise_or);
		}

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(bitwise_or->operands.oir.assignee, bitwise_or->operands.x86.destination_register);

		//This goes in *after* the bitwise or
		insert_instruction_after_given(assignment_instruction, bitwise_or);

		//Let the helper deal with the pxor clear
		insert_pxor_clear_if_needed(assignment_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Select the appropriate bitwise and instruction based on size
 */
static inline instruction_type_t select_bitwise_and_instruction(variable_size_t size){
	switch(size){
		case QUAD_WORD:
			return ANDQ;

		case DOUBLE_WORD:
			return ANDL;

		case WORD:
			return ANDW;

		case BYTE:
			return ANDB;

		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in and instruction\n");
			exit(1);
	}
}


/**
 * Handle a bitwise and operation
 */
static void handle_bitwise_and_instruction(instruction_window_t* window){
	//Grab out the first one
	instruction_t* bitwise_and = window->instruction1;

	//Let the helper determine what the destination type is
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(bitwise_and);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, bitwise_and->operands.oir.operand1->type) == TRUE){
		bitwise_and->operands.oir.operand1 = create_and_insert_converting_move_instruction(bitwise_and, bitwise_and->operands.oir.operand1, destination_type);
	}

	/**
	 * What about op2(if we even have op2)
	 */
	if(bitwise_and->operands.oir.operand2 != NULL
		&& is_converting_move_required(destination_type, bitwise_and->operands.oir.operand2->type) == TRUE){
		bitwise_and->operands.oir.operand2 = create_and_insert_converting_move_instruction(bitwise_and, bitwise_and->operands.oir.operand2, destination_type);
	}

	//We are going to be using a bitwise and instruction regardless so let's get it now
	bitwise_and->instruction_type = select_bitwise_and_instruction(size);

	/**
	 * If we already have the setup we need where op1 and the assignee are the same variable,
	 * we can just leave the instruction as is. If we do not, then we will need temp assignments
	 * to make all of this work
	 */
	if(variables_equal_no_ssa(bitwise_and->operands.oir.assignee, bitwise_and->operands.oir.operand1) == TRUE){
		//Destination is just the assignee
		bitwise_and->operands.x86.destination_register = bitwise_and->operands.oir.assignee;

		/**
		 * If we have no memory access then we can go based off of the second operand. However
		 * if there is memory access we'll need to kick this over to the dedicated rule
		 */
		if(bitwise_and->memory_access_type == NO_MEMORY_ACCESS){
			//Assign the source or the source immediate based on which we need
			if(bitwise_and->operands.oir.operand2 != NULL){
				bitwise_and->operands.x86.source_register1 = bitwise_and->operands.oir.operand2;
			} else {
				bitwise_and->operands.x86.source_immediate = bitwise_and->operands.oir.constant_operand;
			}

		} else {
			handle_base_address_and_addressing_mode_for_instruction(bitwise_and);
		}

		//Rebuild around the instruction
		reconstruct_window(window, bitwise_and);

	/**
	 * Otherwise we've got something like:
	 * 	t4 <- t3 & 2
	 *
	 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
	 * 	like
	 * 	
	 * 	t3 <- t3 & 2
	 * 	t4 <- t3
	 */
	} else {

		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(bitwise_and->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(bitwise_and->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), bitwise_and->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, bitwise_and);

			//This now is op1
			bitwise_and->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		bitwise_and->operands.x86.destination_register = bitwise_and->operands.oir.operand1;

		/**
		 * If we have no memory access then we can go based off of the second operand. However
		 * if there is memory access we'll need to kick this over to the dedicated rule
		 */
		if(bitwise_and->memory_access_type == NO_MEMORY_ACCESS){
			//Assign the source or the source immediate based on which we need
			if(bitwise_and->operands.oir.operand2 != NULL){
				bitwise_and->operands.x86.source_register1 = bitwise_and->operands.oir.operand2;
			} else {
				bitwise_and->operands.x86.source_immediate = bitwise_and->operands.oir.constant_operand;
			}

		} else {
			handle_base_address_and_addressing_mode_for_instruction(bitwise_and);
		}

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(bitwise_and->operands.oir.assignee, bitwise_and->operands.x86.destination_register);

		//This goes in *after* the subtraction
		insert_instruction_after_given(assignment_instruction, bitwise_and);

		//Let the helper deal with the pxor clear
		insert_pxor_clear_if_needed(assignment_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Select the appropriate bitwise xor operation
 */
static inline instruction_type_t select_bitwise_xor_instruction(variable_size_t size){
	switch(size){
		case QUAD_WORD:
			return XORQ;

		case DOUBLE_WORD:
			return XORL;

		case WORD:
			return XORW;

		case BYTE:
			return XORB;

		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in xor instruction\n");
			exit(1);
	}
} 


/**
 * Handle a bitwise exclusive or operation
 */
static void handle_bitwise_exclusive_or_instruction(instruction_window_t* window){
	//Grab out the first one
	instruction_t* bitwise_xor = window->instruction1;

	//Let the helper determine the destination type
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(bitwise_xor);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, bitwise_xor->operands.oir.operand1->type) == TRUE){
		bitwise_xor->operands.oir.operand1 = create_and_insert_converting_move_instruction(bitwise_xor, bitwise_xor->operands.oir.operand1, destination_type);
	}

	/**
	 * What about op2(if we even have op2)
	 */
	if(bitwise_xor->operands.oir.operand2 != NULL
		&& is_converting_move_required(destination_type, bitwise_xor->operands.oir.operand2->type) == TRUE){
		bitwise_xor->operands.oir.operand2 = create_and_insert_converting_move_instruction(bitwise_xor, bitwise_xor->operands.oir.operand2, destination_type);
	}

	//We are going to be using a bitwise xor instruction regardless so let's get it now
	bitwise_xor->instruction_type = select_bitwise_xor_instruction(size);

	/**
	 * If we already have the setup we need where op1 and the assignee are the same variable,
	 * we can just leave the instruction as is. If we do not, then we will need temp assignments
	 * to make all of this work
	 */
	if(variables_equal_no_ssa(bitwise_xor->operands.oir.assignee, bitwise_xor->operands.oir.operand1) == TRUE){
		//Destination is just the assignee
		bitwise_xor->operands.x86.destination_register = bitwise_xor->operands.oir.assignee;

		/**
		 * If we have no memory access then we can handle this here. If we do have memory
		 * access we'll pass this over to the dedicated rule to handle it
		 */
		if(bitwise_xor->memory_access_type == NO_MEMORY_ACCESS){
			//Assign the source or the source immediate based on which we need
			if(bitwise_xor->operands.oir.operand2 != NULL){
				bitwise_xor->operands.x86.source_register1 = bitwise_xor->operands.oir.operand2;
			} else {
				bitwise_xor->operands.x86.source_immediate = bitwise_xor->operands.oir.constant_operand;
			}

		} else {
			handle_base_address_and_addressing_mode_for_instruction(bitwise_xor);
		}

		//Rebuild around the instruction
		reconstruct_window(window, bitwise_xor);

	/**
	 * Otherwise we've got something like:
	 * 	t4 <- t3 & 2
	 *
	 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
	 * 	like
	 * 	
	 * 	t3 <- t3 & 2
	 * 	t4 <- t3
	 */
	} else {

		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(bitwise_xor->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(bitwise_xor->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), bitwise_xor->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, bitwise_xor);

			//This now is op1
			bitwise_xor->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		bitwise_xor->operands.x86.destination_register = bitwise_xor->operands.oir.operand1;

		/**
		 * If we have no memory access then we can handle this here. If we do have memory
		 * access we'll pass this over to the dedicated rule to handle it
		 */
		if(bitwise_xor->memory_access_type == NO_MEMORY_ACCESS){
			//Assign the source or the source immediate based on which we need
			if(bitwise_xor->operands.oir.operand2 != NULL){
				bitwise_xor->operands.x86.source_register1 = bitwise_xor->operands.oir.operand2;
			} else {
				bitwise_xor->operands.x86.source_immediate = bitwise_xor->operands.oir.constant_operand;
			}

		} else {
			handle_base_address_and_addressing_mode_for_instruction(bitwise_xor);
		}

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(bitwise_xor->operands.oir.assignee, bitwise_xor->operands.x86.destination_register);

		//This goes in *after* the subtraction
		insert_instruction_after_given(assignment_instruction, bitwise_xor);

		//Let the helper deal with the pxor clear
		insert_pxor_clear_if_needed(assignment_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Handle a signed modulus operation
 *
 * t3 <- t4 % t5
 *
 * Will become:
 * movl t4, t6 (rax)
 * cltd
 * idivl t5
 * t3 <- t7 (rdx has remainder)
 *
 * As such, this will generate additional instructions for us, making it not
 * a "single instruction" pattern
 *
 * NOTE: We guarantee that the instruction we're after is always the first
 * instruction in the window
 */
static inline void handle_signed_modulus(instruction_window_t* window, generic_type_t* result_type){
	//Firstly, the instruction that we're looking for is the very first one
	instruction_t* modulus_instruction = window->instruction1;
	three_addr_var_t* divisor = NULL;

	//If we need to convert, we'll do that here
	if(is_converting_move_required(result_type, modulus_instruction->operands.oir.operand1->type) == TRUE){
		modulus_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(modulus_instruction, modulus_instruction->operands.oir.operand1, result_type);
	}

	//We first need to move the first operand into RAX
	instruction_t* move_to_rax = emit_move_instruction(emit_temp_var(modulus_instruction->operands.oir.operand1->type), modulus_instruction->operands.oir.operand1);

	//Insert the move to rax before the multiplication instruction
	insert_instruction_before_given(move_to_rax, modulus_instruction);

	//This is just the destination register here
	three_addr_var_t* dividend = move_to_rax->operands.x86.destination_register;

	/**
	 * For a signed division, the CXXX instruction will 
	 * have a secondary destination that holds the higher order bits. We will
	 * capture this if needed here
	 */
	three_addr_var_t* higher_order_dividend_bits = NULL;

	//Now, we'll need the appropriate extension instruction *if* we're doing signed division
	instruction_t* cl_instruction = emit_conversion_instruction(dividend);

	//Store both here
	dividend = cl_instruction->operands.x86.destination_register;
	higher_order_dividend_bits = cl_instruction->operands.x86.destination_register2;

	//Insert this before the mod instruction
	insert_instruction_before_given(cl_instruction, modulus_instruction);

	/**
	 * We can either have a modulus instruction that has no memory access, in which
	 * case we'll need to deal with our operands, or we can have one that does have
	 * memory access
	 */
	instruction_t* division = NULL;
	if(modulus_instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(modulus_instruction->operands.oir.operand2 != NULL){
			//Do we need to do a type conversion? If so, we'll do a converting move here
			if(is_converting_move_required(result_type, modulus_instruction->operands.oir.operand2->type) == TRUE){
				divisor = create_and_insert_converting_move_instruction(modulus_instruction, modulus_instruction->operands.oir.operand2, result_type);

			//Otherwise source 2 is just the op2
			} else {
				divisor = modulus_instruction->operands.oir.operand2;
			}
		
		//Otherwise we'll need a const assignment
		} else {
			//Emit the move
			instruction_t* constant_assignment = emit_constant_move_instruction(emit_temp_var(modulus_instruction->operands.oir.assignee->type), modulus_instruction->operands.oir.constant_operand);

			//This goes right in before the mod
			insert_instruction_before_given(constant_assignment, modulus_instruction);

			//And this now is our divisor
			divisor = constant_assignment->operands.x86.destination_register;
		}
		
		//Now we should have what we need, so we can emit the division instruction
		division = emit_div_instruction(result_type, divisor, dividend, higher_order_dividend_bits, TRUE);

	} else {
		//Emit the division but intentionally leave the divisor NULL
		division = emit_div_instruction(result_type, NULL, dividend, higher_order_dividend_bits, TRUE);

		//Copy over all of the addressing mode operands
		division->operands.oir.source_address_expression = modulus_instruction->operands.oir.source_address_expression;
		division->memory_access_type = READ_FROM_MEMORY;

		//Let the dedicated helper rule convert from OIR to x86
		handle_base_address_and_addressing_mode_for_instruction(division);
	}
	
	//Store the remainder register here
	three_addr_var_t* remainder_register = division->operands.x86.destination_register2;

	//Insert this before the original modulus
	insert_instruction_before_given(division, modulus_instruction);

	//Once we've done all that, we need one final movement operation
	instruction_t* result_movement = emit_move_instruction(modulus_instruction->operands.oir.assignee, remainder_register);

	//Insert this after the original modulus
	insert_instruction_after_given(result_movement, modulus_instruction);

	//Finally we'll delete the old modulus instruction, as we no longer need it
	delete_statement(modulus_instruction);

	//Reconstruct the window starting at the result movement
	reconstruct_window(window, result_movement);
}


/**
 * Handle an unsigned modulus operation
 *
 * t3 <- t4 % t5
 *
 * Will become:
 * movl t4, t6 (rax)
 * xorl %edx
 * divl t5
 * t3 <- t7 (rdx has remainder)
 *
 * As such, this will generate additional instructions for us, making it not
 * a "single instruction" pattern
 *
 * NOTE: We guarantee that the instruction we're after is always the first
 * instruction in the window
 */
static inline void handle_unsigned_modulus(instruction_window_t* window, generic_type_t* result_type){
	//Firstly, the instruction that we're looking for is the very first one
	instruction_t* modulus_instruction = window->instruction1;
	three_addr_var_t* divisor = NULL;

	//If we need to convert, we'll do that here
	if(is_converting_move_required(result_type, modulus_instruction->operands.oir.operand1->type) == TRUE){
		modulus_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(modulus_instruction, modulus_instruction->operands.oir.operand1, result_type);
	}

	//We first need to move the first operand into RAX
	instruction_t* move_to_rax = emit_move_instruction(emit_temp_var(modulus_instruction->operands.oir.operand1->type), modulus_instruction->operands.oir.operand1);

	//Insert the move to rax before the multiplication instruction
	insert_instruction_before_given(move_to_rax, modulus_instruction);

	//This is just the destination register here
	three_addr_var_t* dividend = move_to_rax->operands.x86.destination_register;

	/**
	 * Handle all converting moves/constant assignment moves that we need to here. This only
	 * applies if we have a modulus instruction that does not have memory access
	 */
	if(modulus_instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(modulus_instruction->operands.oir.operand2 != NULL){
			//Do we need to do a type conversion? If so, we'll do a converting move here
			if(is_converting_move_required(result_type, modulus_instruction->operands.oir.operand2->type) == TRUE){
				divisor = create_and_insert_converting_move_instruction(modulus_instruction, modulus_instruction->operands.oir.operand2, result_type);

			//Otherwise source 2 is just the op2
			} else {
				divisor = modulus_instruction->operands.oir.operand2;
			}
		
		//Otherwise we'll need a const assignment
		} else {
			//Emit the move
			instruction_t* constant_assignment = emit_constant_move_instruction(emit_temp_var(result_type), modulus_instruction->operands.oir.constant_operand);

			//This goes right in before the mod
			insert_instruction_before_given(constant_assignment, modulus_instruction);

			//And this now is our divisor
			divisor = constant_assignment->operands.x86.destination_register;
		}
	}

	/**
	 * For unsigned division, which is what modulus is, we need to completely 0 out the %rdx register.
	 * This is in contrast to signed division where we intentionally extend to said register. Here we will
	 * just clean it out
	 */
	three_addr_var_t* cleared_rdx = emit_temp_var(modulus_instruction->operands.oir.assignee->type);

	//Get the instruction out
	instruction_t* clear_instruction = emit_gp_register_clear_instruction(cleared_rdx);

	//This goes in before the given instruction
	insert_instruction_before_given(clear_instruction, modulus_instruction);

	/**
	 * Based on what kind of memory access we ahve we'll either emit this using the 
	 * regular operands or we'll use the addressing mode
	 */
	instruction_t* division = NULL;
	if(modulus_instruction->memory_access_type == NO_MEMORY_ACCESS){
		division = emit_div_instruction(result_type, divisor, dividend, cleared_rdx, FALSE);
	} else {
		//Intentionally leave the divisor blank
		division = emit_div_instruction(result_type, NULL, dividend, cleared_rdx, FALSE);

		//Copy over all of the addressing mode operands
		division->operands.oir.source_address_expression = modulus_instruction->operands.oir.source_address_expression;
		division->memory_access_type = READ_FROM_MEMORY;

		//Let the dedicated helper rule convert from OIR to x86
		handle_base_address_and_addressing_mode_for_instruction(division);
	}
	
	//Store the remainder register here
	three_addr_var_t* remainder_register = division->operands.x86.destination_register2;

	//Insert this before the original modulus
	insert_instruction_before_given(division, modulus_instruction);

	//Once we've done all that, we need one final movement operation
	instruction_t* result_movement = emit_move_instruction(modulus_instruction->operands.oir.assignee, remainder_register);

	//Insert this after the original modulus
	insert_instruction_after_given(result_movement, modulus_instruction);

	//Finally we'll delete the old modulus instruction, as we no longer need it
	delete_statement(modulus_instruction);

	//Reconstruct the window starting at the result movement
	reconstruct_window(window, result_movement);
}


/**
 * Handle a modulus(remainder) operation
 * Handle a division operation
 *
 * t3 <- t4 % t5
 *
 * Will become:
 * movl t4, t6 (rax)
 * cltd
 * idivl t5
 * t3 <- t7 (rdx has remainder)
 *
 * As such, this will generate additional instructions for us, making it not
 * a "single instruction" pattern
 *
 * NOTE: We guarantee that the instruction we're after is always the first
 * instruction in the window
 */
static inline void handle_modulus_instruction(instruction_window_t* window){
	//Firstly, the instruction that we're looking for is the very first one
	instruction_t* modulus_instruction = window->instruction1;

	//Determine the result type here
	generic_type_t* result_type = get_destination_type_for_binary_operation_instruction(modulus_instruction);

	//Is the type signed
	u_int8_t is_signed = is_type_signed(result_type);

	//Dynamic dispatch based on what we need
	if(is_signed == TRUE){
		handle_signed_modulus(window, result_type);
	} else {
		handle_unsigned_modulus(window, result_type);
	}
}


/**
 * Select an unsigned multiplication instruction based on the given size
 */
static inline instruction_type_t select_unsigned_mulitplication_instruction(variable_size_t size){
	switch (size) {
		case BYTE:
			return MULB;

		case WORD:
			return MULW;

		case DOUBLE_WORD:
			return MULL;

		case QUAD_WORD:
			return MULQ;

		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in multiplication instruction\n");
			exit(1);
	}
}


/**
 * Handle an unsigned multiplication operation
 *
 * Because of the extra instructions that this will generate, this will count as
 * a multiple instruction selection pattern
 *
 * x <- a * 2;
 *
 * mov $3, %rax <- Source is always in RAX
 * mull %rcx -> result in rax
 * The second operand is what the argument is
 *
 * NOTE: this is always the first instruction in the instruction window
 *
 * We've already determined the destination type when we did the dynamic dispatch into here,
 * so we will pass that along as a parameter to avoid redoing work
 *
 * An important note - since we use the one operand unsigned multiplication instruction, we
 * clobber the %rdx register whenever we do this. Even though we do not use it, this is 
 * something that we need to account for
 *
 * NOTE: THE EXPLICIT SOURCE IS ALWAYS IN THE SECOND SOURCE REGISTER
*/
static void handle_unsigned_multiplication_instruction(instruction_window_t* window, generic_type_t* destination_type){
	//Instruction 1 is the multiplication instruction
	instruction_t* multiplication_instruction = window->instruction1;

	//We'll need to know the variables size
	variable_size_t size = get_type_size(destination_type);

	//We can select our type now
	multiplication_instruction->instruction_type = select_unsigned_mulitplication_instruction(size);

	/**
	 * Unsigned multiplication instructions have a primary rax destination, a spillover
	 * rdx destination, and an implicit rax source
	 */
	three_addr_var_t* rax_destination = emit_temp_var(destination_type);
	three_addr_var_t* rdx_destination = emit_temp_var(destination_type);

	/**
	 * We'll need holders for the implicit and explicit sources here because
	 * we may intelligently reorder to save on instructions
	 */
	three_addr_var_t* implicit_rax_source;
	three_addr_var_t* explicit_source;

	/**
	 * If we need to convert our first operand now is the time. This will never be NULL so we are safe
	 * with this
	 */
	if(is_converting_move_required(destination_type, multiplication_instruction->operands.oir.operand1->type) == TRUE){
		multiplication_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(multiplication_instruction, multiplication_instruction->operands.oir.operand1, destination_type);
	}

	/**
	 * Based on whether or not we have memory access here, we will handle the 
	 * unsigned multiplication in several different ways
	 */
	if(multiplication_instruction->memory_access_type == NO_MEMORY_ACCESS){
		/**
		 * Determine what our implicit source(rax) and explicit source(on the instruction)
		 * should be.
		 *
		 * We should be intelligently reordering instructions here so that if we do have a constant
		 * operand, we treat that as the implicit source. The only way that that works is because
		 * we're doing multiplication here. Division and modulo it would never work. This will allow 
		 * us to minimize the number of move instructions
		 */
		if(multiplication_instruction->operands.oir.constant_operand == NULL){
			/**
			 * If we do *not* have a constant operand, then we will move op1 into rax, and use op2 as the
			 * explicit source
			 */
			instruction_t* move_to_rax = emit_move_instruction(emit_temp_var(destination_type), multiplication_instruction->operands.oir.operand1);

			//This goes in before the given
			insert_instruction_before_given(move_to_rax, multiplication_instruction);

			//The implicit source comes from the move
			implicit_rax_source = move_to_rax->operands.x86.destination_register;

			/**
			 * If we are here then we know that we have a second operand. We'll check and see if conversions
			 * are needed
			 */
			if(is_converting_move_required(destination_type, multiplication_instruction->operands.oir.operand2->type) == TRUE){
				multiplication_instruction->operands.oir.operand2 = create_and_insert_converting_move_instruction(multiplication_instruction, multiplication_instruction->operands.oir.operand2, destination_type);
			}

			//This is the explicit source
			explicit_source = multiplication_instruction->operands.oir.operand2;

		/**
		 * This means we do have a constant. In this case, we will reorder the operands to put the constant into %rax, and
		 * first operand as the explicit source
		 */
		} else {
			//We first need to move the first operand into RAX
			instruction_t* constant_move_to_rax = emit_constant_move_instruction(emit_temp_var(destination_type), multiplication_instruction->operands.oir.constant_operand);

			//Insert the move to rax before the multiplication instruction
			insert_instruction_before_given(constant_move_to_rax, multiplication_instruction);

			//The implicit source comes from here
			implicit_rax_source = constant_move_to_rax->operands.x86.destination_register;

			//And the explicit source is operand1
			explicit_source = multiplication_instruction->operands.oir.operand1;
		}

		/**
		 * Now setup the multiplication instruction itself. This will include moving
		 * over the implicit source into source_register1 and dealing with the two destinations
		 */
		multiplication_instruction->operands.x86.source_register1 = implicit_rax_source;
		multiplication_instruction->operands.x86.source_register2 = explicit_source;
		multiplication_instruction->operands.x86.destination_register = rax_destination;
		multiplication_instruction->operands.x86.destination_register2 = rdx_destination;
		
	/**
	 * If we get here then we do have a memory access, so we'll need to make the first operand the implicit
	 * rax source regarldess
	 */
	} else {
		//Get operand1 in %rax
		instruction_t* move_to_rax = emit_move_instruction(emit_temp_var(destination_type), multiplication_instruction->operands.oir.operand1);

		//This goes in before the given
		insert_instruction_before_given(move_to_rax, multiplication_instruction);

		//The implicit source comes from the move
		implicit_rax_source = move_to_rax->operands.x86.destination_register;

		//Let our special helper deal with the addressing operation
		handle_base_address_and_addressing_mode_for_instruction(multiplication_instruction);

		/**
		 * Now setup the multiplication instruction itself. This will include moving
		 * over the implicit source into source_register1 and dealing with the two destinations.
		 * Note that in this instance the second source register is not populated
		 */
		multiplication_instruction->operands.x86.source_register1 = implicit_rax_source;
		multiplication_instruction->operands.x86.destination_register = rax_destination;
		multiplication_instruction->operands.x86.destination_register2 = rdx_destination;
	}

	/**
	 * Once everything is done, we'll need to move the result out of %rax destination into what our actual assignee was
	 */
	instruction_t* result_movement = emit_move_instruction(multiplication_instruction->operands.oir.assignee, multiplication_instruction->operands.x86.destination_register);

	//Insert the result movement instruction to be after the multiplication operation
	insert_instruction_after_given(result_movement, multiplication_instruction);

	//Insert a pxor clear if need be
	insert_pxor_clear_if_needed(result_movement);

	//We now need to reset the window here
	reconstruct_window(window, result_movement);
}


/**
 * Select a signed multiplication based on a size
 */
static inline instruction_type_t select_signed_multiplication_instruction(variable_size_t size){
	switch (size) {
		case BYTE:
			return IMULB;

		case WORD:
			return IMULW;

		case DOUBLE_WORD:
			return IMULL;

		case QUAD_WORD:
			return IMULQ;

		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in multiplication instruction\n");
			exit(1);
	}
}


/**
 * Handle a signed multiplication operation
 *
 * A multiplication operation can be different based on size and sign
 *
 * We've already determined the destination type by the time we get here, so we'll just pass that along
 * as a second parameter
 */
static void handle_signed_multiplication_instruction(instruction_window_t* window, generic_type_t* destination_type){
	//Grab out the first one
	instruction_t* multiplication_instruction = window->instruction1;

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	//We are going to be using a signed imull instruction regardless so let's get it now
	multiplication_instruction->instruction_type = select_signed_multiplication_instruction(size);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, multiplication_instruction->operands.oir.operand1->type) == TRUE){
		multiplication_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(multiplication_instruction, multiplication_instruction->operands.oir.operand1, destination_type);
	}

	/**
	 * If we have no memory access here, then we can either have a register or a constant occupying the second
	 * area. Otherwise, we have an addressing operation as the second operand which we can handle using the helper
	 */
	if(multiplication_instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(multiplication_instruction->operands.oir.operand2 != NULL){
			//Emit a converting move if we need it
			if(is_converting_move_required(destination_type, multiplication_instruction->operands.oir.operand2->type) == TRUE){
				multiplication_instruction->operands.oir.operand2 = create_and_insert_converting_move_instruction(multiplication_instruction, multiplication_instruction->operands.oir.operand2, destination_type);
			}

			multiplication_instruction->operands.x86.source_register1 = multiplication_instruction->operands.oir.operand2;

		} else {
			multiplication_instruction->operands.x86.source_immediate = multiplication_instruction->operands.oir.constant_operand;
		}

	} else {
		//Let the helper handle the memory addressing
		handle_base_address_and_addressing_mode_for_instruction(multiplication_instruction);
	}

	/**
	 * If we already have the setup we need where op1 and the assignee are the same variable,
	 * we can just leave the instruction as is. If we do not, then we will need temp assignments
	 * to make all of this work
	 */
	if(variables_equal_no_ssa(multiplication_instruction->operands.oir.assignee, multiplication_instruction->operands.oir.operand1) == TRUE){
		//Destination is just the assignee
		multiplication_instruction->operands.x86.destination_register = multiplication_instruction->operands.oir.assignee;

		//Rebuild around the instruction
		reconstruct_window(window, multiplication_instruction);

	/**
	 * Otherwise we've got something like:
	 * 	t4 <- t3 * 2
	 *
	 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
	 * 	like
	 * 	
	 * 	t3 <- t3 * 2
	 * 	t4 <- t3
	 */
	} else {
		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(multiplication_instruction->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(multiplication_instruction->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), multiplication_instruction->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, multiplication_instruction);

			//This now is op1
			multiplication_instruction->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		multiplication_instruction->operands.x86.destination_register = multiplication_instruction->operands.oir.operand1;

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(multiplication_instruction->operands.oir.assignee, multiplication_instruction->operands.x86.destination_register);

		//This goes in *after* the multiplication
		insert_instruction_after_given(assignment_instruction, multiplication_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Select an SSE multiplication instruction based on the size
 */
static inline instruction_type_t select_sse_multiplication_instruction(variable_size_t size){
	switch(size){
		case SINGLE_PRECISION:
			return MULSS;

		case DOUBLE_PRECISION:
			return MULSD;

		default:
			fprintf(stderr, "Fatal internal compiler error: invalid assignee size for SSE multiplication instruction\n");
			exit(1);
	}
}


/**
 * Handle an SSE multiplication instruction. By the time we get here, we already
 * know that we're dealing with an SSE operation. This instruction will generate
 * converting moves if such moves are required
 *
 * We've already determine the result type by the time we get in here, so why not just use that? We pass
 * that in as a second argument
 *
 * NOTE: SSE multiplication instructions never contain constants
 */
static void handle_sse_multiplication_instruction(instruction_window_t* window, generic_type_t* destination_type){
	//Grab out the first one
	instruction_t* multiplication_instruction = window->instruction1;

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	//We are going to be using a mulsX instruction regardless so let's get it now
	multiplication_instruction->instruction_type = select_sse_multiplication_instruction(size);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, multiplication_instruction->operands.oir.operand1->type) == TRUE){
		multiplication_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(multiplication_instruction, multiplication_instruction->operands.oir.operand1, destination_type);
	}

	/**
	 * SSE multiplication instructions will either have a register source or a memory
	 * movement source. We will need to handle both cases here
	 */
	if(multiplication_instruction->memory_access_type == NO_MEMORY_ACCESS){
		//We know that we are going to have an op2 here so now is the time to check
		if(is_converting_move_required(destination_type, multiplication_instruction->operands.oir.operand2->type) == TRUE){
			multiplication_instruction->operands.oir.operand2 = create_and_insert_converting_move_instruction(multiplication_instruction, multiplication_instruction->operands.oir.operand2, destination_type);
		}

		//This is always the source register
		multiplication_instruction->operands.x86.source_register1 = multiplication_instruction->operands.oir.operand2;

	/**
	 * Otherwise, we have an addressing operation source so we will call out to the handler to let that take care of it
	 */
	} else {
		//Let the helper take care of it
		handle_base_address_and_addressing_mode_for_instruction(multiplication_instruction);
	}

	/**
	 * If we already have the setup we need where op1 and the assignee are the same variable,
	 * we can just leave the instruction as is. If we do not, then we will need temp assignments
	 * to make all of this work
	 */
	if(variables_equal_no_ssa(multiplication_instruction->operands.oir.assignee, multiplication_instruction->operands.oir.operand1) == TRUE){
		//Destination is just the assignee
		multiplication_instruction->operands.x86.destination_register = multiplication_instruction->operands.oir.assignee;

		//Rebuild around the instruction
		reconstruct_window(window, multiplication_instruction);

	/**
	 * Otherwise we've got something like:
	 * 	t4 <- t3 * 2
	 *
	 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
	 * 	like
	 * 	
	 * 	t3 <- t3 * 2
	 * 	t4 <- t3
	 */
	} else {
		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(multiplication_instruction->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(multiplication_instruction->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), multiplication_instruction->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, multiplication_instruction);

			//This now is op1
			multiplication_instruction->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		multiplication_instruction->operands.x86.destination_register = multiplication_instruction->operands.oir.operand1;


		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(multiplication_instruction->operands.oir.assignee, multiplication_instruction->operands.x86.destination_register);

		//This goes in *after* the multiplication
		insert_instruction_after_given(assignment_instruction, multiplication_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Handle a multiplication operation. This rule acts as a multiplexor into the
 * actual processing rules based on type
 */
static inline void handle_multiplication_instruction(instruction_window_t* window){
	//We'll need to extract what our result actually is
	instruction_t* multiplication_instruction = window->instruction1;

	//Let the helper extract the result type
	generic_type_t* result_type = get_destination_type_for_binary_operation_instruction(multiplication_instruction);

	switch(result_type->basic_type_token){
		case F32:
		case F64:
			handle_sse_multiplication_instruction(window, result_type);
			break;

		case I8:
		case I16:
		case I32:
		case I64:
			handle_signed_multiplication_instruction(window, result_type);
			break;

		default:
			handle_unsigned_multiplication_instruction(window, result_type);
			break;
	}
}


/**
 * t4 <- t2 / t3 
 *
 * Will become:
 * movl t2, t5(rax)
 * cltd
 * idivl t3(divide by t3, we already guarantee this is a temp var(register))
 * movl t5, t4 (rax has quotient)
 * 
 * As such, this will generate additional instructions for us, making it not
 * a "single instruction" pattern
 *
 * We already have the destination type by the time we get here so we pass it along
 * as a parameter
 *
 * NOTE: We guarantee that the instruction we're after is always the first
 * instruction in the window
 */
static void handle_signed_division(instruction_window_t* window, generic_type_t* destination_type){
	//Firstly, the instruction that we're looking for is the very first one
	instruction_t* original_instruction = window->instruction1;

	//A temp holder for the final second source variable
	three_addr_var_t* divisor;

	//If we need to convert, we'll do that here
	if(is_converting_move_required(destination_type, original_instruction->operands.oir.operand1->type) == TRUE){
		original_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(original_instruction, original_instruction->operands.oir.operand1, destination_type);
	}

	//We first need to move the first operand into RAX
	instruction_t* move_to_rax = emit_move_instruction(emit_temp_var(original_instruction->operands.oir.operand1->type), original_instruction->operands.oir.operand1);

	//Insert the move to rax before the multiplication instruction
	insert_instruction_before_given(move_to_rax, original_instruction);

	//This is just the destination register here
	three_addr_var_t* dividend = move_to_rax->operands.x86.destination_register;

	/**
	 * For a signed division, the CXXX instruction will 
	 * have a secondary destination that holds the higher order bits. We will
	 * capture this if needed here
	 */
	three_addr_var_t* higher_order_dividend_bits = NULL;

	//We need to use the CL instruction since we're doing signed division
	instruction_t* cl_instruction = emit_conversion_instruction(dividend);

	//Capute both the lower and higher order bit fields
	dividend = cl_instruction->operands.x86.destination_register;
	higher_order_dividend_bits = cl_instruction->operands.x86.destination_register2;

	//Insert this before the given
	insert_instruction_before_given(cl_instruction, original_instruction);

	/**
	 * Based on what memory access we have here we'll either be able
	 * to emit the division instruction directly or we'll need to
	 * emit it half-baked and fill in the operands
	 */
	instruction_t* division;
	if(original_instruction->memory_access_type == NO_MEMORY_ACCESS){
		/**
		 * If we have an op2(dividing two variables), we'll handle all of our converting moves here. We'll
		 * also account for the case that we have a constant to take care of
		 */
		if(original_instruction->operands.oir.operand2 != NULL){
			//Do we need to do a type conversion? If so, we'll do a converting move here
			if(is_converting_move_required(destination_type, original_instruction->operands.oir.operand2->type) == TRUE){
				divisor = create_and_insert_converting_move_instruction(original_instruction, original_instruction->operands.oir.operand2, destination_type);

			//Otherwise divisor is just the op2
			} else {
				divisor = original_instruction->operands.oir.operand2;
			}

		//Otherwise we have a constant - x86 division doesn't support having these as operands so we'll need a move
		} else {
			//Emit the constant move
			instruction_t* constant_move = emit_constant_move_instruction(emit_temp_var(destination_type), original_instruction->operands.oir.constant_operand);

			//Now we'll insert this before the division instruction
			insert_instruction_before_given(constant_move, original_instruction);

			//This is the divisor now
			divisor = constant_move->operands.x86.destination_register;
		}

		//Now we should have what we need, so we can emit the division instruction
		division = emit_div_instruction(destination_type, divisor, dividend, higher_order_dividend_bits, TRUE);

	} else {
		//Let the helper emit the division instruction but leave the divisor(op2) empty
		division = emit_div_instruction(destination_type, NULL, dividend, higher_order_dividend_bits, TRUE);

		//Copy all of the addressing info over
		division->operands.oir.source_address_expression = original_instruction->operands.oir.source_address_expression;
		division->memory_access_type = READ_FROM_MEMORY;
		
		//Now invoke the helper to translate from OIR into x86
		handle_base_address_and_addressing_mode_for_instruction(division);
	}

	//The quotient is the destination register
	three_addr_var_t* quotient = division->operands.x86.destination_register;

	//Insert this before the division instruction
	insert_instruction_before_given(division, original_instruction);

	//Once we've done all that, we need one final movement operation
	instruction_t* result_movement = emit_move_instruction(original_instruction->operands.oir.assignee, quotient);

	//Insert this before the original division instruction
	insert_instruction_before_given(result_movement, original_instruction);

	//Add this in if it's needed
	insert_pxor_clear_if_needed(result_movement);

	//Delete the division instruction
	delete_statement(original_instruction);

	//Reconstruct the window here
	reconstruct_window(window, result_movement);
}


/**
 * t4 <- t2 / t3 
 *
 * Will become:
 * movl t2, t5(rax)
 * xorl %edx MUST CLEAR EDX
 * divl t3(divide by t3, we already guarantee this is a temp var(register))
 * movl t5, t4 (rax has quotient)
 * 
 * As such, this will generate additional instructions for us, making it not
 * a "single instruction" pattern
 *
 * We already have the destination type by the time we get here, so we pass
 * it along as a parameter
 *
 * NOTE: We guarantee that the instruction we're after is always the first
 * instruction in the window
 */
static void handle_unsigned_division(instruction_window_t* window, generic_type_t* destination_type){
	//Firstly, the instruction that we're looking for is the very first one
	instruction_t* original_instruction = window->instruction1;

	//A temp holder for the final second source variable
	three_addr_var_t* divisor;

	//If we need to convert, we'll do that here
	if(is_converting_move_required(destination_type, original_instruction->operands.oir.operand1->type) == TRUE){
		//Let the helper deal with it
		original_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(original_instruction, original_instruction->operands.oir.operand1, destination_type);
	}

	//We first need to move the first operand into RAX
	instruction_t* move_to_rax = emit_move_instruction(emit_temp_var(original_instruction->operands.oir.operand1->type), original_instruction->operands.oir.operand1);

	//Insert the move to rax before the multiplication instruction
	insert_instruction_before_given(move_to_rax, original_instruction);

	//This is just the destination register here
	three_addr_var_t* dividend = move_to_rax->operands.x86.destination_register;

	/**
	 * If we have no memory access then we may need to handle converting moves/constant moves
	 * so we'll do that now
	 */
	if(original_instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(original_instruction->operands.oir.operand2 != NULL){
			//Do we need to do a type conversion? If so, we'll do a converting move here
			if(is_converting_move_required(destination_type, original_instruction->operands.oir.operand2->type) == TRUE){
				divisor = create_and_insert_converting_move_instruction(original_instruction, original_instruction->operands.oir.operand2, destination_type);

			//Otherwise divisor is just the op2
			} else {
				divisor = original_instruction->operands.oir.operand2;
			}

		//Otherwise we have a constant - x86 division doesn't support having these as operands so we'll need a move
		} else {
			//Emit the constant move
			instruction_t* constant_move = emit_constant_move_instruction(emit_temp_var(destination_type), original_instruction->operands.oir.constant_operand);

			//Now we'll insert this before the division instruction
			insert_instruction_before_given(constant_move, original_instruction);

			//This is the divisor now
			divisor = constant_move->operands.x86.destination_register;
		}
	}

	/**
	 * For unsigned division, we need to completely 0 out the %rdx register.
	 * This is in contrast to signed division where we intentionally extend to said register. Here we will
	 * just clean it out
	 */
	three_addr_var_t* cleared_rdx = emit_temp_var(destination_type);

	//Get the instruction out
	instruction_t* clear_instruction = emit_gp_register_clear_instruction(cleared_rdx);

	//This goes in before the given instruction
	insert_instruction_before_given(clear_instruction, original_instruction);

	/**
	 * Now we should have what we need, so we can emit the division instruction
	 * 
	 * If we have no memory access, we can emit the division instruction with the divisor
	 * directly. If we do have memory access, then we'll need to copy over the addressing
	 * operands and let the selector convert those properly
	 */
	instruction_t* division = NULL;
	if(original_instruction->memory_access_type == NO_MEMORY_ACCESS){
		division = emit_div_instruction(destination_type, divisor, dividend, cleared_rdx, FALSE);
	} else {
		//Emit with no divisor
		division = emit_div_instruction(destination_type, NULL, dividend, cleared_rdx, FALSE);

		//Copy all of the addressing info over
		division->operands.oir.source_address_expression = original_instruction->operands.oir.source_address_expression;
		division->memory_access_type = READ_FROM_MEMORY;

		//Now invoke the helper to translate from OIR into x86
		handle_base_address_and_addressing_mode_for_instruction(division);
	}

	//The quotient is the destination register
	three_addr_var_t* quotient = division->operands.x86.destination_register;

	//Insert this before the division instruction
	insert_instruction_before_given(division, original_instruction);

	//Once we've done all that, we need one final movement operation
	instruction_t* result_movement = emit_move_instruction(original_instruction->operands.oir.assignee, quotient);

	//Insert this before the original division instruction
	insert_instruction_before_given(result_movement, original_instruction);

	//Add in the clear instruction if need be
	insert_pxor_clear_if_needed(result_movement);

	//Delete the division instruction
	delete_statement(original_instruction);

	//Reconstruct the window here
	reconstruct_window(window, result_movement);
}


/**
 * Select an appropriate SSE division instruction based on size
 */
static inline instruction_type_t select_sse_division_instruction(variable_size_t size){
	switch(size){
		case SINGLE_PRECISION:
			return DIVSS;

		case DOUBLE_PRECISION:
			return DIVSD;

		default:
			fprintf(stderr, "Fatal internal compiler error: invalid assignee size for SSE division instruction\n");
			exit(1);
	}
}


/**
 * Handle an SSE multiplication instruction. By the time we get here, we already
 * know that we're dealing with an SSE operation. This instruction will generate
 * converting moves if such moves are required
 *
 * We already have the destination type by the time we get here so we pass it along
 * as a parameter
 */
static void handle_sse_division_instruction(instruction_window_t* window, generic_type_t* destination_type){
	//Grab out the first one
	instruction_t* division_instruction = window->instruction1;

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, division_instruction->operands.oir.operand1->type) == TRUE){
		division_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(division_instruction, division_instruction->operands.oir.operand1, destination_type);
	}

	/**
	 * Do the same for op2 if op2 exists
	 */
	if(division_instruction->operands.oir.operand2 != NULL 
			&& is_converting_move_required(destination_type, division_instruction->operands.oir.operand2->type) == TRUE){
		division_instruction->operands.oir.operand2 = create_and_insert_converting_move_instruction(division_instruction, division_instruction->operands.oir.operand2, destination_type);
	}

	//We are going to be using a divsX instruction regardless so let's get it now
	division_instruction->instruction_type = select_sse_division_instruction(size);

	/**
	 * If we already have the setup we need where op1 and the assignee are the same variable,
	 * we can just leave the instruction as is. If we do not, then we will need temp assignments
	 * to make all of this work
	 */
	if(variables_equal_no_ssa(division_instruction->operands.oir.assignee, division_instruction->operands.oir.operand1) == TRUE){
		//Destination is just the assignee
		division_instruction->operands.x86.destination_register = division_instruction->operands.oir.assignee;

		/**
		 * If we have no memory access then we'll use operand2 for the source register. Otherwise,
		 * we'll need to select our addressing mode expression
		 */
		if(division_instruction->memory_access_type == NO_MEMORY_ACCESS){
			division_instruction->operands.x86.source_register1 = division_instruction->operands.oir.operand2;
		} else {
			handle_base_address_and_addressing_mode_for_instruction(division_instruction);
		}

		//Rebuild around the instruction
		reconstruct_window(window, division_instruction);

	/**
	 * Otherwise we've got something like:
	 * 	t4 <- t3 / 2
	 *
	 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
	 * 	like
	 * 	
	 * 	t3 <- t3 / 2
	 * 	t4 <- t3
	 */
	} else {
		
		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(division_instruction->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(division_instruction->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), division_instruction->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, division_instruction);

			//This now is op1
			division_instruction->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		division_instruction->operands.x86.destination_register = division_instruction->operands.oir.operand1;

		/**
		 * If we have no memory access then we'll use operand2 for the source register. Otherwise,
		 * we'll need to select our addressing mode expression
		 */
		if(division_instruction->memory_access_type == NO_MEMORY_ACCESS){
			division_instruction->operands.x86.source_register1 = division_instruction->operands.oir.operand2;
		} else {
			handle_base_address_and_addressing_mode_for_instruction(division_instruction);
		}

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(division_instruction->operands.oir.assignee, division_instruction->operands.x86.destination_register);

		//This goes in *after* the multiplication
		insert_instruction_after_given(assignment_instruction, division_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * Handle a division operation
 *
 * This rule simply multiplexes for us into the two specialized rules that
 * we really want to be using
 */
static inline void handle_division_instruction(instruction_window_t* window){
	//Assume it is instruction 1 always
	instruction_t* division_instruction = window->instruction1;

	//Grab the destination type from the helper
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(division_instruction);

	/**
	 * To dispatch properly here - if we don't have a floating point
	 * division instruction, we split via signedness. Otherwise we just let
	 * the float rule deal with it
	 */
	if(IS_FLOATING_POINT(destination_type) == FALSE){
		u_int8_t is_signed = is_type_signed(destination_type);

		if(is_signed == TRUE){
			handle_signed_division(window, destination_type);
		} else {
			handle_unsigned_division(window, destination_type);
		}

	} else {
		handle_sse_division_instruction(window, destination_type);
	}
}


/**
 * Select the appropriate set type given the circumstances, including the operand and the signedness
 */
static inline instruction_type_t select_appropriate_set_stmt(ollie_token_t op, u_int8_t is_signed){
	if(is_signed == TRUE){
		switch(op){
			case G_THAN:
				return SETG;
			case L_THAN:
				return SETL;
			case G_THAN_OR_EQ:
				return SETGE;
			case L_THAN_OR_EQ:
				return SETLE;
			case NOT_EQUALS:
				return SETNE;
			case EQUALS:
				return SETE;
			default:
				return SETE;
		}

	} else {
		switch(op){
			case G_THAN:
				return SETA;
			case L_THAN:
				return SETB;
			case G_THAN_OR_EQ:
				return SETAE;
			case L_THAN_OR_EQ:
				return SETBE;
			case NOT_EQUALS:
				return SETNE;
			case EQUALS:
				return SETE;
			default:
				return SETE;
		}
	}
}


/**
 * Emit a setX instruction directly
 */
static inline instruction_t* emit_setX_instruction(ollie_token_t op, three_addr_var_t* destination_register, three_addr_var_t* relies_on, u_int8_t is_signed){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//We'll need to give it the assignee
	stmt->operands.x86.destination_register = destination_register;

	//What do we relie on
	stmt->operands.oir.operand1 = relies_on;

	//We'll determine the actual instruction type using the helper
	stmt->instruction_type = select_appropriate_set_stmt(op, is_signed);

	//Once that's done, we'll return
	return stmt;
}


/**
 * Emit a special kind of move instruction that takes a value out of SSE(xmm) registers and puts it into a 32 bit GP register.
 * In practice this is only used by ollie for moving masks around after FP comparisons. It would look something
 * like:
 * 	movd %xmm0, %eax
 *
 * In practice, this is only ever going to be used for floating point "set" statements where we are dealing with
 * something like "let x:i32 = 3.44 < 32.2"(not exactly that but that's the context)
 */
static inline instruction_t* emit_movd_instruction(three_addr_var_t* general_purpose_destination, three_addr_var_t* sse_source){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Give it the assignee
	stmt->operands.x86.destination_register = general_purpose_destination;

	//And the operand
	stmt->operands.x86.source_register1 = sse_source;

	//Now set the instruction type
	stmt->instruction_type = MOVD;

	//And finally, we give it back
	return stmt;
}


/**
 * Handle a cmp operation. This is used whenever we have
 * relational operation.
 *
 * All comparison instructions have a symbolic assignee created. The question
 * of whether or not to use the assignee needs to be determined here, since
 * the actual cmpX instruction does not naturally produce and output, it just
 * sets flags. We have custom logic in this block do determine whether or not 
 * that flag setting is needed
 *
 * NOTE: we always assume that instruction1 in the window is our target
 */
static void handle_cmp_instruction(instruction_window_t* window){
	instruction_t* instruction = window->instruction1;

	/**
	 * First step - determine if this cmp instruction is *exclusively* used
	 * by a branch statement or if we are going to need to expand it out
	 * more. By default, we assume it is just being used by a branch
	 */
	u_int8_t used_by_branch_only = instruction->operands.oir.assignee->sets_cc;

	//Store the result type
	generic_type_t* operator_type = get_destination_type_for_binary_operation_instruction(instruction);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(operator_type);

	//Get the signedness and the floating point status
	u_int8_t type_signed = is_type_signed(operator_type);

	//Store where or not it's a floating point type
	u_int8_t is_floating_point = IS_FLOATING_POINT(operator_type);
	//Handle any/all converting moves that are going to be needed here
	if(is_converting_move_required(operator_type, instruction->operands.oir.operand1->type) == TRUE){
		instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(instruction, instruction->operands.oir.operand1, operator_type);
	}

	//Same for op2, except this could be null
	if(instruction->operands.oir.operand2 != NULL && is_converting_move_required(operator_type, instruction->operands.oir.operand2->type) == TRUE){
		instruction->operands.oir.operand2 = create_and_insert_converting_move_instruction(instruction, instruction->operands.oir.operand2, operator_type);
	}

	//If this is only used by a branch(which is the most common type to have), we will handle here
	if(used_by_branch_only == TRUE){
		//Select this instruction
		instruction->instruction_type = select_cmp_instruction(size);

		//Move as needed
		instruction->operands.x86.source_register1 = instruction->operands.oir.operand1;

		/**
		 * We can either see a CMP with no memory access and a register/immediate source,
		 * or we can see one that will have an addressing mode expression as its second
		 * operand
		 */
		if(instruction->memory_access_type == NO_MEMORY_ACCESS){
			if(instruction->operands.oir.operand2 != NULL){
				instruction->operands.x86.source_register2 = instruction->operands.oir.operand2;
			} else {
				instruction->operands.x86.source_immediate = instruction->operands.oir.constant_operand;
			}

		} else {
			handle_base_address_and_addressing_mode_for_instruction(instruction);
		}

	/**
	 * If we make it here, then we will need to leverage different setting logic
	 * based on the kind of operand. Floats have a completely different path as compared
	 * to regular instructions
	 */
	} else {
		//Not FP, so we can just select normally
		if(is_floating_point == FALSE){
			//Select this instruction
			instruction->instruction_type = select_cmp_instruction(size);

			//Move as needed
			instruction->operands.x86.source_register1 = instruction->operands.oir.operand1;

			/**
			 * We can either see a CMP with no memory access and a register/immediate source,
			 * or we can see one that will have an addressing mode expression as its second
			 * operand
			 */
			if(instruction->memory_access_type == NO_MEMORY_ACCESS){
				if(instruction->operands.oir.operand2 != NULL){
					instruction->operands.x86.source_register2 = instruction->operands.oir.operand2;
				} else {
					instruction->operands.x86.source_immediate = instruction->operands.oir.constant_operand;
				}

			} else {
				handle_base_address_and_addressing_mode_for_instruction(instruction);
			}

			//We'll now need to insert inbetween here. These relie on the result of the comparison instruction. The set instruction
			//is required to use a byte sized register so we can't just set the assignee and move on
			instruction_t* set_instruction = emit_setX_instruction(instruction->op, emit_temp_var(u8), instruction->operands.oir.operand1, type_signed);

			//The set instruction goes right after the cmp instruction
			insert_instruction_after_given(set_instruction, instruction);

			//Move from the set instruction's assignee to this instruction's assignee
			instruction_t* final_move = emit_move_instruction(instruction->operands.oir.assignee, set_instruction->operands.x86.destination_register);

			//This final move goes right after the set instruction
			insert_instruction_after_given(final_move, set_instruction);

			//Rebuild the window around the last instruction that we added
			reconstruct_window(window, final_move);

		} else {
			//Cache the original destination var
			three_addr_var_t* original_destination = instruction->operands.oir.assignee;

			//Since the CMPSS/CMPSD operations *do* overwrite the destintatoin, we need to emit a copy of op1 first
			instruction_t* copying_move = emit_move_instruction(emit_temp_var(instruction->operands.oir.operand1->type), instruction->operands.oir.operand1);

			//Grab a reference to the duplicated version
			three_addr_var_t* copied_op1 = copying_move->operands.x86.destination_register;

			//This copying move needs to go in before the cmp
			insert_instruction_before_given(copying_move, instruction);

			//Now let's handle selection for our instruction
			switch(size){
				case SINGLE_PRECISION:
					instruction->instruction_type = CMPSS;
					break;
					
				case DOUBLE_PRECISION:
					instruction->instruction_type = CMPSD;
					break;

				//We should never hit this. If we do something went very wrong
				default:
					printf("Fatal internal compiler error: unreachable path hit in CMP selector\n");
					exit(1);
			}

			//Now let's assign the destination/source. Remember that it's essential to use the copied_op1 in the destination
			//so that we don't run into any issues with registers being overwritten
			instruction->operands.x86.destination_register = copied_op1;

			/**
			 * We can either see a CMP with no memory access and a register/immediate source,
			 * or we can see one that will have an addressing mode expression as its second
			 * operand
			 *
			 * NOTE: for these special comparison operations, the source_register1 is actually
			 * the second operand because we overwrite the destination, similar to an addition
			 * or subtractino instruction
			 */
			if(instruction->memory_access_type == NO_MEMORY_ACCESS){
				instruction->operands.x86.source_register1 = instruction->operands.oir.operand2;
			} else {
				handle_base_address_and_addressing_mode_for_instruction(instruction);
			}

			//Now that we've done all that, we need to emit a move instruction that takes the copied op1 and puts it into
			//a general purpose register(32 bit)
			three_addr_var_t* general_purpose_destination = emit_temp_var(u32);

			//Move the result(in op1) into the GP destination
			instruction_t* move_mask = emit_movd_instruction(general_purpose_destination, copied_op1);
			
			//This instruction goes in after the current one
			insert_instruction_after_given(move_mask, instruction);

			/**
			 * Even though our movd instruction does need to have a double word
			 * destination, once it's been moved we can treat that GP register however
			 * we please. This is important because the original destination may not be
			 * 32 bits wide. To accommodate this, we will adjust the types now
			 */
			three_addr_var_t* true_general_purpose_destination = general_purpose_destination;
			if(original_destination->type->type_size < general_purpose_destination->type->type_size){
				//Straight duplicate here
				true_general_purpose_destination = emit_var_copy(general_purpose_destination);

				//Copy the type/variable size on over
				true_general_purpose_destination->type = original_destination->type;
				true_general_purpose_destination->variable_size = original_destination->variable_size;
			}

			//Now that we have this done, we can finally *and* the gp destination and 1 together. We will
			//get 1 if our result is true and 0 if it is not true
			instruction_t* and_mask = emit_and_with_constant_source_instruction(true_general_purpose_destination, emit_direct_integer_or_char_constant(1, u32));

			//This and mask goes in after the move mask
			insert_instruction_after_given(and_mask, move_mask);

			//And finally, we're going to emit one last copy of the GP destination into the actual destination as described
			//by the original instruction
			instruction_t* final_move = emit_move_instruction(original_destination, true_general_purpose_destination);

			//Add this in after the and mask
			insert_instruction_after_given(final_move, and_mask);

			//Rebuild the window around the last instruction that we added
			reconstruct_window(window, final_move);
		}
	}
}


/**
 * Handle a subtraction operation. This may generate extra instructions
 * depending on whether or not we have a setup where op1 and the assignee
 * are the same variable or not
 */
static void handle_subtraction_instruction(instruction_window_t* window){
	//Grab out the first one
	instruction_t* subtraction_instruction = window->instruction1;

	//The destination type
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(subtraction_instruction);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, subtraction_instruction->operands.oir.operand1->type) == TRUE){
		subtraction_instruction->operands.oir.operand1 = create_and_insert_converting_move_instruction(subtraction_instruction, subtraction_instruction->operands.oir.operand1, destination_type);
	}

	/**
	 * Handling the second operand: operand2/constant_operand/addressing mode operation
	 *
	 * Subtraction instructions are one of the several instructions in x86 that allow for the source
	 * to be a memory access operation. If we are configured to do that, then operand2 *and* the 
	 * constant operand will be NULL, so we will need to have special handling to support it
	 */
	if(subtraction_instruction->memory_access_type == NO_MEMORY_ACCESS){
		//Assign the source or the source immediate based on which we need
		if(subtraction_instruction->operands.oir.operand2 != NULL){
			if(is_converting_move_required(destination_type, subtraction_instruction->operands.oir.operand2->type) == TRUE){
				subtraction_instruction->operands.oir.operand2 = create_and_insert_converting_move_instruction(subtraction_instruction, subtraction_instruction->operands.oir.operand2, destination_type);
			}

			subtraction_instruction->operands.x86.source_register1 = subtraction_instruction->operands.oir.operand2;
		} else {
			subtraction_instruction->operands.x86.source_immediate = subtraction_instruction->operands.oir.constant_operand;
		}

	/**
	 * If we get here then we do have a from-memory movement. We will need to handle the addressing mode
	 * and cut out somme of the validations that we had to do above
	 */
	} else {
		handle_base_address_and_addressing_mode_for_instruction(subtraction_instruction);
	}

	//We are going to be using a subtraction instruction regardless so let's get it now
	subtraction_instruction->instruction_type = select_sub_instruction(size);

	/**
	 * If we already have the setup we need where op1 and the assignee are the same variable,
	 * we can just leave the instruction as is. If we do not, then we will need temp assignments
	 * to make all of this work
	 */
	if(variables_equal_no_ssa(subtraction_instruction->operands.oir.assignee, subtraction_instruction->operands.oir.operand1) == TRUE){
		//Destination is just the assignee
		subtraction_instruction->operands.x86.destination_register = subtraction_instruction->operands.oir.assignee;

		//Rebuild around the subtraction instruction
		reconstruct_window(window, subtraction_instruction);

	/**
	 * Otherwise we've got something like:
	 * 	t4 <- t3 + 2
	 *
	 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
	 * 	like
	 * 	
	 * 	t3 <- t3 + 2
	 * 	t4 <- t3
	 */
	} else {
		/**
		 * If this is either not a temp var *or* we have a use count that is higher than
		 * one(can happen with value numbering), then we'll need to emit another
		 * temp assignment
		 */
		if(subtraction_instruction->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
			|| get_use_count_for_variable(subtraction_instruction->operands.oir.operand1) > 1){

			instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), subtraction_instruction->operands.oir.operand1);

			//Put this before the instruction
			insert_instruction_before_given(temp_assigment, subtraction_instruction);

			//This now is op1
			subtraction_instruction->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
		}

		//The destination register is op1
		subtraction_instruction->operands.x86.destination_register = subtraction_instruction->operands.oir.operand1;

		//Move the destination register into the actual assignee now
		instruction_t* assignment_instruction = emit_move_instruction(subtraction_instruction->operands.oir.assignee, subtraction_instruction->operands.x86.destination_register);

		//This goes in *after* the subtraction
		insert_instruction_after_given(assignment_instruction, subtraction_instruction);

		//Let the helper deal with the pxor clear
		insert_pxor_clear_if_needed(assignment_instruction);

		//Rebuild the whole window around this
		reconstruct_window(window, assignment_instruction);
	}
}


/**
 * A very simple helper function that selects the right add instruction based
 * solely on variable size. Done to avoid code duplication
 */
static inline instruction_type_t select_add_instruction(variable_size_t size){
	//Go based on size
	switch(size){
		case BYTE:
			return ADDB;
		case WORD:
			return ADDW;
		case DOUBLE_WORD:
			return ADDL;
		case QUAD_WORD:
			return ADDQ;
		case SINGLE_PRECISION:
			return ADDSS;
		case DOUBLE_PRECISION:
			return ADDSD;
		default:
			printf("Fatal internal compiler error: undefined/invalid destination variable size encountered in add instruction\n");
			exit(1);
	}
}


/**
 * Handle an addition operation
 *
 * There are 2 varieties of addition instructions, we can split based on if
 * op1 and assignee are the same
 *
 * CASE 1:
 * t23 <- t23 + 34
 * addl $34, t23
 *
 * CASE 2:
 * 	t23 <- t22 + 34
 * 	leal 34(t22), t23
 *
 * This avoids us having to add instructions and is a nice little efficiency boost
 *
 * NOTE: this may be a bin_op_with_const or a regular bin_op. We need to be
 * able to handle both cases
 */
static void handle_addition_instruction(instruction_window_t* window){
	//Grab out the first one
	instruction_t* original_addition = window->instruction1;

	//Let the helper unpack/decide what the destination type is
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(original_addition);

	//Determine what our size is off the bat
	variable_size_t size = get_type_size(destination_type);

	/**
	 * Does op1 need an expanding/converting move? If so we will do that right now
	 * and create it
	 */
	if(is_converting_move_required(destination_type, original_addition->operands.oir.operand1->type) == TRUE){
		original_addition->operands.oir.operand1 = create_and_insert_converting_move_instruction(original_addition, original_addition->operands.oir.operand1, destination_type);
	}

	/**
	 * Do the same thing for op2. Do remember that there is a good chance it is NULL though
	 */
	if(original_addition->operands.oir.operand2 != NULL){
		if(is_converting_move_required(destination_type, original_addition->operands.oir.operand2->type) == TRUE){
			original_addition->operands.oir.operand2 = create_and_insert_converting_move_instruction(original_addition, original_addition->operands.oir.operand2, destination_type);
		}
	}

	/**
	 * If we have a case where there is *no* memory access, we have a few
	 * options:
	 *  NO Memory access:
	 * 		1.) Assignee and operand1 are equal, we can just turn it into an addX instruction directly
	 * 		2.) They're not equal, the size is valid for lea, and it is advantageous for us to do so -> convert to lea
	 * 		3.) Not valid for lea/we don't want do, make it work by creating a fake assignee so that they match
	 * 	WITH Memory Access:
	 * 		1.) Assignee and operand1 are equal, we can just turn it into an addX instruction directly
	 * 		3.) Not valid for lea/we don't want do, make it work by creating a fake assignee so that they match
	 */
	if(original_addition->memory_access_type == NO_MEMORY_ACCESS){
		/**
		 * Case 1: equal variables like x_1 <- x_0 + 2, we can just make this addq $2, x_1
		 */
		if(variables_equal_no_ssa(original_addition->operands.oir.assignee, original_addition->operands.oir.operand1) == TRUE){
			//Get the appropriate add instuction
			original_addition->instruction_type = select_add_instruction(size);

			original_addition->operands.x86.destination_register = original_addition->operands.oir.assignee;

			//Assign the source or the source immediate based on which we need
			if(original_addition->operands.oir.operand2 != NULL){
				original_addition->operands.x86.source_register1 = original_addition->operands.oir.operand2;
			} else {
				original_addition->operands.x86.source_immediate = original_addition->operands.oir.constant_operand;
			}

			//Rebuilt the entire window around this
			reconstruct_window(window, original_addition);

		/**
		 * Case 2: we have unequal variables *and* we can make this into a lea like: x_1 <- y_1 + 2 ==> leaq 2(y_1), x_1
		 */
		} else if(is_type_valid_for_addition_to_lea_conversion(size) == TRUE
				&& (original_addition->operands.oir.assignee->variable_type != VARIABLE_TYPE_TEMP
					|| original_addition->operands.oir.operand1 == stack_pointer_variable)){
			//Get the lea that we need
			original_addition->instruction_type = select_lea_instruction(size);

			//Address calc 1 is always op1
			original_addition->operands.x86.address_register1 = original_addition->operands.oir.operand1;
			
			//Based on the constant status we do it one way or the other
			if(original_addition->statement_type == THREE_ADDR_CODE_BIN_OP_STMT){
				original_addition->operands.x86.addressing_mode = ADDRESSING_MODE_REGISTERS_ONLY;
				original_addition->operands.x86.address_register2 = original_addition->operands.oir.operand2;

			} else {
				original_addition->operands.x86.addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;
				original_addition->operands.x86.address_offset = original_addition->operands.oir.constant_operand;
			}

			/**
			 * If we require a converting move between the original assignee and this one, we will need
			 * to use a temp var as the actual assignee and insert that here
			 */
			if(is_converting_move_required(original_addition->operands.oir.assignee->type, destination_type) == TRUE){
				//We'll need a temp var for this
				three_addr_var_t* temp_destination = emit_temp_var(destination_type);

				//The fianl destination actually comes from the instruction
				three_addr_var_t* final_destination = original_addition->operands.oir.assignee;

				//This is what the lea will point to
				original_addition->operands.x86.destination_register = temp_destination;

				//Now we can emit the move
				instruction_t* move_instruction = emit_move_instruction(final_destination, temp_destination);

				//This goes right after the addition
				insert_instruction_after_given(move_instruction, original_addition);

				//Let the helper deal with the pxor clear
				insert_pxor_clear_if_needed(move_instruction);

				//Rebuild everything around is
				reconstruct_window(window, move_instruction);

			} else {
				//We can just use the assignee directly
				original_addition->operands.x86.destination_register = original_addition->operands.oir.assignee;

				//Rebuilt the entire window around this
				reconstruct_window(window, original_addition);
			}

		/**
		 * Case 3: Otherwise we've got something like:
		 * 	t4 <- t3 + 2
		 *
		 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
		 * 	like
		 * 	
		 * 	t3 <- t3 + 2
		 * 	t4 <- t3
		 */
		} else {
			//Get the appropriate add instuction
			original_addition->instruction_type = select_add_instruction(size);

			/**
			 * If this is a not a temp var *or* we have a higher use count, we'll emit
			 * an extra assignment to ensure we aren't overwriting things here
			 */
			if(original_addition->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
				|| get_use_count_for_variable(original_addition->operands.oir.operand1) > 1){

				instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), original_addition->operands.oir.operand1);

				//Put this before the instruction
				insert_instruction_before_given(temp_assigment, original_addition);

				//This now is op1
				original_addition->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
			}

			//The destination register is op1
			original_addition->operands.x86.destination_register = original_addition->operands.oir.operand1;

			//Assign the source or the source immediate based on which we need
			if(original_addition->operands.oir.operand2 != NULL){
				original_addition->operands.x86.source_register1 = original_addition->operands.oir.operand2;
			} else {
				original_addition->operands.x86.source_immediate = original_addition->operands.oir.constant_operand;
			}

			//Move the destination register into the actual assignee now
			instruction_t* assignment_instruction = emit_move_instruction(original_addition->operands.oir.assignee, original_addition->operands.x86.destination_register);

			//This goes in *after* the subtraction
			insert_instruction_after_given(assignment_instruction, original_addition);

			//Rebuild the whole window around this
			reconstruct_window(window, assignment_instruction);
		}

	/**
	 * Otherwise we have a from memory movement. If this is the case then we always have to handle the 
	 * addressing mode in the same way
	 */
	} else {
		/**
		 * Case 1: equal variables like x_1 <- x_0 + LOAD(<address>), we can just make this addq LOAD(<address>), x_1
		 */
		if(variables_equal_no_ssa(original_addition->operands.oir.assignee, original_addition->operands.oir.operand1) == TRUE){
			//Get the appropriate add instuction
			original_addition->instruction_type = select_add_instruction(size);

			//This is always our destination
			original_addition->operands.x86.destination_register = original_addition->operands.oir.assignee;

			//Let the helper take care of this
			handle_base_address_and_addressing_mode_for_instruction(original_addition);

			//Rebuilt the entire window around this
			reconstruct_window(window, original_addition);

		/**
		 * Case 3: Otherwise we've got something like:
		 * 	t4 <- t3 + LOAD(<address>)
		 *
		 * 	We'll need to make it so that the assignee and the op1 are the same. We'd do something
		 * 	like
		 * 	
		 * 	t3 <- t3 + LOAD(<address>)
		 * 	t4 <- t3
		 */
		} else {
			//Get the appropriate add instuction
			original_addition->instruction_type = select_add_instruction(size);

			/**
			 * If this is a not a temp var *or* we have a higher use count, we'll emit
			 * an extra assignment to ensure we aren't overwriting things here
			 */
			if(original_addition->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP
				|| get_use_count_for_variable(original_addition->operands.oir.operand1) > 1){

				instruction_t* temp_assigment = emit_move_instruction(emit_temp_var(destination_type), original_addition->operands.oir.operand1);

				//Put this before the instruction
				insert_instruction_before_given(temp_assigment, original_addition);

				//This now is op1
				original_addition->operands.oir.operand1 = temp_assigment->operands.x86.destination_register;
			}

			//The destination register is op1
			original_addition->operands.x86.destination_register = original_addition->operands.oir.operand1;

			//Now we handle the addressing mode
			handle_base_address_and_addressing_mode_for_instruction(original_addition);

			//Move the destination register into the actual assignee now
			instruction_t* assignment_instruction = emit_move_instruction(original_addition->operands.oir.assignee, original_addition->operands.x86.destination_register);

			//This goes in *after* the subtraction
			insert_instruction_after_given(assignment_instruction, original_addition);

			//Rebuild the whole window around this
			reconstruct_window(window, assignment_instruction);
		}
	}
}


/**
 * Emit a conditional move instruction based on the op we're given. This is done in order to increase versatility of this
 * helper function and reduce the need for extra code
 *
 * The op's are one-to-one mappings for relational ops only. We're kind of hijacking the token system here but it will work
 *
 * NOTE: cmovX instructions are only valid for word, double word, and quad word sized operands
 */
static inline instruction_t* emit_cmovX_instruction(three_addr_var_t* destination_variable, three_addr_var_t* source, ollie_token_t op, u_int8_t is_type_signed){
	//First we allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));
	//Extract the requested destination size
	variable_size_t destination_size = get_type_size(destination_variable->type);

	/**
	 * Emit the conditional move instruction based on type signedness and
	 * destination size
	 */
	if(is_type_signed == TRUE){
		switch(op){
			case NOT_EQUALS:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVNEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVNEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVNEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case EQUALS:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case G_THAN:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVGW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVGL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVGQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case G_THAN_OR_EQ:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVGEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVGEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVGEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case L_THAN:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVLW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVLL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVLQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case L_THAN_OR_EQ:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVLEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVLEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVLEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			default:
				printf("Fatal internal compiler error: Unknown op passed in for CMOVX selector. Review source code to see tokens supported\n");
				exit(1);
		}

	} else {
		switch(op){
			case NOT_EQUALS:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVNEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVNEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVNEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case EQUALS:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;
				
			case G_THAN:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVAW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVAL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVAQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case G_THAN_OR_EQ:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVAEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVAEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVAEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case L_THAN:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVBW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVBL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVBQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			case L_THAN_OR_EQ:
				switch(destination_size){
					case WORD:
						instruction->instruction_type = CMOVBEW;
						break;
					case DOUBLE_WORD:
						instruction->instruction_type = CMOVBEL;
						break;
					case QUAD_WORD:
						instruction->instruction_type = CMOVBEQ;
						break;
					default:
						fprintf(stderr, "Fatal internal compiler error: invalid variable size detected in cmovX emitter\n");
						exit(1);
				}

				break;

			default:
				printf("Fatal internal compiler error: Unknown op passed in for CMOVX selector. Review source code to see tokens supported\n");
				exit(1);
		}
	}

	//Assign these two over
	instruction->operands.x86.source_register1 = source;
	instruction->operands.x86.destination_register = destination_variable;

	//And give it back
	return instruction;
}


/**
 * Emit a direct floating point comparison instruction(ucomiss, ucomisd, comiss, or comisd) 
 *
 * The caller has the option to use ordered/unordered instructions
 */
static inline instruction_t* emit_float_comparison_instruction(three_addr_var_t* source_register, three_addr_var_t* source_register2, u_int8_t use_unordered){
	//Allocate the instruction
	instruction_t* comparison_instruction = calloc(1, sizeof(instruction_t));

	//Run through the values here
	if(use_unordered == FALSE){
		switch(source_register->variable_size){
			case SINGLE_PRECISION:
				comparison_instruction->instruction_type = COMISS;
				break;

			case DOUBLE_PRECISION:
				comparison_instruction->instruction_type = COMISD;
				break;

			//This should never happen
			default:
				printf("Fatal internal compiler error: attempt to use a non-float variable for float instruction\n");
				exit(1);
		}

	} else {
		switch(source_register->variable_size){
			case SINGLE_PRECISION:
				comparison_instruction->instruction_type = UCOMISS;
				break;

			case DOUBLE_PRECISION:
				comparison_instruction->instruction_type = UCOMISD;
				break;

			//This should never happen
			default:
				printf("Fatal internal compiler error: attempt to use a non-float variable for float instruction\n");
				exit(1);
		}
	}

	//Add in both registers
	comparison_instruction->operands.x86.source_register1 = source_register;
	comparison_instruction->operands.x86.source_register2 = source_register2;

	//Emit a dummy temp var in the assignee for tracking reasons. This will not
	//be used anywhere else
	comparison_instruction->operands.oir.assignee = emit_temp_var(u8);

	//Give the instruction back
	return comparison_instruction;
}


/**
 * Emit a test instruction directly - bypassing the instruction selection step
 *
 * Test instructions inherently have no assignee as they don't modify registers
 *
 * NOTE: This may only be used DURING the process of register selection
 */
static inline instruction_t* emit_direct_test_instruction(three_addr_var_t* op1, three_addr_var_t* op2){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//We'll need the size to select the appropriate instruction
	variable_size_t size = get_type_size(op1->type);

	//Select the size appropriately
	switch(size){
		case QUAD_WORD:
			instruction->instruction_type = TESTQ;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = TESTL;
			break;
		case WORD:
			instruction->instruction_type = TESTW;
			break;
		case BYTE:
			instruction->instruction_type = TESTB;
			break;
		default:
			break;
	}

	//Then we'll set op1 and op2 to be the source registers
	instruction->operands.x86.source_register1 = op1;
	instruction->operands.x86.source_register2 = op2;

	//And now we'll give it back
	return instruction;
}


/**
 * Handle a logical OR instruction
 * 
 * ** General purpose case **
 *
 * t32 <- t32 || t19
 *
 * Will become:
 *
 * orq t19, t32 <---------- bitwise or
 * setne t33 <------------ if it isn't 0, we eval to TRUE(1)
 * movzx t33, t32  <-------------- move this into the result
 *
 * ** Floating point case **
 * t32(int) <- t33(float) || t34(float)
 *
 * movl $1, t37 	 <--- Load up a 1 because cmovX can't have immediate values
 * pxor t35, t35  	 <--- Get a value that's 0, we'll use it for comparing
 * ucomiss t35, t33  <--- Compare t33 against 0
 * setp t36			 <--- Set the parity flag. If t33 was NaN, in Ollie, that counts as not 0
 * cmovne t37, t36   <--- Conditionally move t37 into t36 if the ZF isn't set
 * ucomiss t35, t34  <--- Compare t34 against 0
 * setp t38			 <--- If t34 was NaN, set this as true because NaN != 0
 * cmovne t37, t38   <--- Move the 1 into our result *if* ZF isn't set
 * orl t36, t38	 	 <--- Finally *or* the two results
 * t32 <- t38 		 <--- Assign the result over
 *
 * Our final logical and result is in t38
 *
 * NOTE: We guarantee that the first instruction in the window is the one that
 * we're after in this case
 */
static void handle_logical_or_instruction(instruction_window_t* window){
	//Grab it out for convenience
	instruction_t* logical_or = window->instruction1;

	//Let the helper determine the destination type
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(logical_or);

	//Is this a floating point operation or not? This will determine how we handle things
	u_int8_t is_floating_point = IS_FLOATING_POINT(destination_type);

	/**
	 * Create and insert converting moves if it is required for op1
	 */
	if(is_converting_move_required(destination_type, logical_or->operands.oir.operand1->type) == TRUE){
		logical_or->operands.oir.operand1 = create_and_insert_converting_move_instruction(logical_or, logical_or->operands.oir.operand1, destination_type);
	}

	/**
	 * Create and insert converting moves if it is required for op2
	 */
	if(is_converting_move_required(destination_type, logical_or->operands.oir.operand2->type) == TRUE){
		logical_or->operands.oir.operand2 = create_and_insert_converting_move_instruction(logical_or, logical_or->operands.oir.operand2, destination_type);
	}

	/**
	 * For a general purpose logical or, we are going to need to ensure
	 * that the op1 is fine with being overwritten. This is because
	 * we are performing an or on the entire thing. This is not the case
	 * for the floating point operation because we're just using the test
	 * command
	 */
	if(is_floating_point == FALSE){
		//If this is not a temp var then we will make it one
		if(logical_or->operands.oir.operand1->variable_type != VARIABLE_TYPE_TEMP){
			//Emit the move
 			instruction_t* move_to_temp = emit_move_instruction(emit_temp_var(destination_type), logical_or->operands.oir.operand1);

			//Add this into the block
			insert_instruction_before_given(move_to_temp, logical_or);

			//The op1 now is this one's destination 
			logical_or->operands.oir.operand1 = move_to_temp->operands.x86.destination_register;
		}

		//Save the after instruction
		instruction_t* after_logical_or = window->instruction2;

		//Let's first emit the or instruction
		instruction_t* or_instruction = emit_or_instruction(logical_or->operands.oir.operand1, logical_or->operands.oir.operand2);

		//Now we need the setne instruction
		instruction_t* setne_instruction = emit_setne_instruction(emit_temp_var(u8), logical_or->operands.oir.operand1);

		//Flag that thsi relies on the above or instruction
		setne_instruction->operands.oir.operand1 = logical_or->operands.oir.operand1;

		//Now we can delete the old logical or instruction
		delete_statement(logical_or);

		//First insert the or instruction
		insert_instruction_before_given(or_instruction, after_logical_or);

		//Then we need the setne
		insert_instruction_before_given(setne_instruction, after_logical_or);

		//Emit and insert our final move. Note that this function will handle
		instruction_t* move_instruction = emit_and_insert_move_instruction(logical_or->operands.oir.assignee, setne_instruction->operands.x86.destination_register, after_logical_or, INSERTION_ORDER_BEFORE);

		//Reconstruct the window starting at the movzbl
		reconstruct_window(window, move_instruction);

	//Otherwise we are dealing with the floating point case
	} else {
		//Hold onto what the floating point type is
		generic_type_t* operand_type = logical_or->operands.oir.operand1->type;

		/**
		 * For all of our holders here, we have a unique case. We need the op1/op2
		 * results to be 1 byte for the setp instructions, and we'll need our
		 * cmovX holders to be at least 2 bytes. We will achieve this by using
		 * variable copying here. Whatever our end variable size is it does 
		 * not matter to us
		 */
		three_addr_var_t* op1_result = emit_temp_var(u8);
		three_addr_var_t* op2_result = emit_temp_var(u8);

		//We'll also need holders for the result of the op1/op2 CMOVNE instructions
		three_addr_var_t* op1_cmovne_result = emit_var_copy(op1_result);
		three_addr_var_t* op2_cmovne_result = emit_var_copy(op2_result);

		//Make the size a u32 
		op1_cmovne_result->type = u32;
		op2_cmovne_result->type = u32;

		//This is a "DOUBLE_WORD" sized variable for compliance reasons with the conditional move's limitations
		op1_cmovne_result->variable_size = DOUBLE_WORD;
		op2_cmovne_result->variable_size = DOUBLE_WORD;

		//We'll need something to hold onto the one for us
		three_addr_var_t* one_temporary_holder = emit_temp_var(u32);

		//We'll also need a variable that's been 0'd out to compare with
		three_addr_var_t* zeroed_out_variable = emit_temp_var(operand_type);

		//The first thing that we need is an assignment to 1
		instruction_t* assign_one = emit_constant_move_instruction(one_temporary_holder, emit_direct_integer_or_char_constant(1, one_temporary_holder->type));

		//This goes in after the logical and
		insert_instruction_after_given(assign_one, logical_or);

		//Emit the PXOR instruction to get 0
		instruction_t* clear_instruction = emit_sse_register_clear_instruction(zeroed_out_variable);

		//We'll put this right after the logical and
		insert_instruction_after_given(clear_instruction, assign_one);
		
		//Now compare the op1 against 0 using FP comparison
		instruction_t* op1_comparison = emit_float_comparison_instruction(logical_or->operands.oir.operand1, zeroed_out_variable, TRUE);

		//This goes right after the clear instruction
		insert_instruction_after_given(op1_comparison, clear_instruction);

		//Following that, we'll need our setp instruction
		instruction_t* op1_setp = emit_setp_instruction(op1_result, op1_comparison->operands.oir.assignee);

		//Throw this in after the comparison
		insert_instruction_after_given(op1_setp, op1_comparison);

		//Following this, we'll need our conditional move to take place
		instruction_t* op1_conditional_move = emit_cmovX_instruction(op1_cmovne_result, one_temporary_holder, NOT_EQUALS, FALSE);

		//This goes in after the setP
		insert_instruction_after_given(op1_conditional_move, op1_setp);
		
		//Now compare the op2 against 0 using FP comparison
		instruction_t* op2_comparison = emit_float_comparison_instruction(logical_or->operands.oir.operand2, zeroed_out_variable, TRUE);

		//This goes right after the op1 conditional move 
		insert_instruction_after_given(op2_comparison, op1_conditional_move);

		//Following that, we'll need our setp instruction
		instruction_t* op2_setp = emit_setp_instruction(op2_result, op2_comparison->operands.oir.assignee);

		//Throw this in after the comparison for op2
		insert_instruction_after_given(op2_setp, op2_comparison);

		//Following this, we'll need our conditional move to take place
		instruction_t* op2_conditional_move = emit_cmovX_instruction(op2_cmovne_result, one_temporary_holder, NOT_EQUALS, FALSE);

		//This goes in after the setP
		insert_instruction_after_given(op2_conditional_move, op2_setp);

		//Emit the loigcal or, the final result is in the op1_setp
		instruction_t* final_or = emit_or_instruction(op1_setp->operands.x86.destination_register, op2_setp->operands.x86.destination_register);

		//This goes after the conditional move
		insert_instruction_after_given(final_or, op2_conditional_move);

		//And we need one final assignment into the destination
		instruction_t* final_assignment = emit_and_insert_move_instruction(logical_or->operands.oir.assignee, final_or->operands.x86.destination_register, final_or, INSERTION_ORDER_AFTER);

		//And after all of that, the logical or is now useless to us so we will scrap it
		delete_statement(logical_or);

		//Reconstruct the window starting at the final move
		reconstruct_window(window, final_assignment);
	}
}


/**
 * Handle a logical and instruction
 *
 *
 * ** General Purpose case **
 *
 * t32 <- t32 && t19
 *
 * This will translate to:
 * testq t32, t32 <----- is this 0?
 * setne t33 <----------- if it's not make this one
 * testq t19, 19 <------- Is this 0?
 * setne t34 <------------ If it's not, make it a one
 * andq t33, t34 <---------- let's see if they're both 0, both 1, etc
 * movzx t34, t32 <---------- store t34 with the result
 *
 * Since this will spawn multiple instructions, it will be invoked from the multiple instruction
 * pattern selector
 * 
 * ** Floating point case **
 * t32(int) <- t33(float) && t34(float)
 *
 * movl $1, t37 	 <--- Load up a 1 because cmovX can't have immediate values
 * pxor t35, t35  	 <--- Get a value that's 0, we'll use it for comparing
 * ucomiss t35, t33  <--- Compare t33 against 0
 * setp t36			 <--- Set the parity flag. If t33 was NaN, in Ollie, that counts as not 0
 * cmovne t37, t36   <--- Conditionally move t37 into t36 if the ZF isn't set
 * ucomiss t35, t34  <--- Compare t34 against 0
 * setp t38			 <--- If t34 was NaN, set this as true because NaN != 0
 * cmovne t37, t38   <--- Move the 1 into our result *if* ZF isn't set
 * andl t36, t38	 <--- Finally *and* the two results
 * t32 <- t38 		 <--- Assign the result over
 *
 * Our final logical and result is in t38
 * 
 * NOTE: We guarantee that the first instruction in the window is the one that we're after
 * in this case
 */
static void handle_logical_and_instruction(instruction_window_t* window){
	//Grab it out for convenience
	instruction_t* logical_and = window->instruction1;

	//The destination type is determined by the helper
	generic_type_t* destination_type = get_destination_type_for_binary_operation_instruction(logical_and);

	/**
	 * Create and insert converting moves if it is required for op1
	 */
	if(is_converting_move_required(destination_type, logical_and->operands.oir.operand1->type) == TRUE){
		logical_and->operands.oir.operand1 = create_and_insert_converting_move_instruction(logical_and, logical_and->operands.oir.operand1, destination_type);
	}

	/**
	 * Create and insert converting moves if it is required for op2
	 */
	if(is_converting_move_required(destination_type, logical_and->operands.oir.operand2->type) == TRUE){
		logical_and->operands.oir.operand2 = create_and_insert_converting_move_instruction(logical_and, logical_and->operands.oir.operand2, destination_type);
	}

	//Is this a floating point logical and or not?
	u_int8_t is_floating_point = IS_FLOATING_POINT(destination_type);

	//If this is not a floating point operation(most common)
	if(is_floating_point == FALSE){
		//These operands - did they already come from a setX instruction
		//or not? An example would be if we're doing something like x > y && y < z.
		u_int8_t op1_came_from_setX = FALSE;
		u_int8_t op2_came_from_setX = FALSE;

		//Store the result variable for both of our test paths
		three_addr_var_t* op1_result;
		three_addr_var_t* op2_result;

		//Preserve this for ourselves
		instruction_t* after_logical_and = logical_and->next_statement;

		//Grab a cursor to see where the operands came from
		instruction_t* cursor = logical_and->previous_statement;

		/**
		 * Crawl back through the block to try and see if we can tell
		 * where these all came from. Worst case we need to crawl the whole
		 * block, which isn't bad because these blocks aren't enormous 99.9% of
		 * the time
		 */
		while(cursor != NULL){
			/**
			 * Did we find where op1 got assigned?. If so, check to see
			 * if the operation that made it generated a truthful byte value(0 or 1)
			 * or not
			 */
			if(variables_equal(logical_and->operands.oir.operand1, cursor->operands.oir.assignee)){
				if(does_operator_generate_truthful_byte_value(cursor->op) == TRUE){
					op1_came_from_setX = TRUE;
				}

			//Give op2 the exact same treatment
			} else if(variables_equal(logical_and->operands.oir.operand2, cursor->operands.oir.assignee)){
				if(does_operator_generate_truthful_byte_value(cursor->op) == TRUE){
					op2_came_from_setX = TRUE;
				}
			}

			//Push it back
			cursor = cursor->previous_statement;
		}

		//We expect that it *not* being from setX is the most likely case
		if(op1_came_from_setX == FALSE){
			//Let's first emit our test instruction
			instruction_t* test_instruction = emit_direct_test_instruction(logical_and->operands.oir.operand1, logical_and->operands.oir.operand1);

			//Emit a var to hold the result of op1
			op1_result = emit_temp_var(u8);

			//Now we'll need a setne(not zero) instruction that will the op1 result
			instruction_t* set_instruction = emit_setne_instruction(op1_result, logical_and->operands.oir.operand1);

			//IMPORTANT - flag that this depends on the source register
			set_instruction->operands.oir.operand1 = test_instruction->operands.x86.source_register1;

			//Insert these in order. The test comes first, then the set(relies on the flags from test)
			insert_instruction_before_given(test_instruction, after_logical_and);
			insert_instruction_before_given(set_instruction, after_logical_and);

		} else {
			//If we make it here, we know that op1 already came from a setX instruction. So, we can just
			//assign here and be done
			op1_result = emit_var_copy(logical_and->operands.oir.operand1);
			//We will emit a type-coerced version of our value
			op1_result->type = u8;
			op1_result->variable_size = get_type_size(u8);
		}

		//We expect that it *not* being from
		//setX is the most likely case
		if(op2_came_from_setX == FALSE){
			//Test the 2 together
			instruction_t* test_instruction = emit_direct_test_instruction(logical_and->operands.oir.operand2, logical_and->operands.oir.operand2);

			//Emit a var to hold the result of op2
			op2_result = emit_temp_var(u8);

			//Set if it's not zero
			instruction_t* set_instruction = emit_setne_instruction(op2_result, logical_and->operands.oir.operand1);

			//IMPORTANT - flag that this depends on the source register
			set_instruction->operands.oir.operand1 = test_instruction->operands.x86.source_register1;

			//Insert these in order. The test comes first, then the set(relies on the flags from test)
			insert_instruction_before_given(test_instruction, after_logical_and);
			insert_instruction_before_given(set_instruction, after_logical_and);
		} else {
			//If we make it here, we know that op2 already came from a setX instruction. So, we can just
			//assign here and be done
			op2_result = emit_var_copy(logical_and->operands.oir.operand2);
			//We will emit a type-coerced version of our value
			op2_result->type = u8;
			op2_result->variable_size = get_type_size(u8);
		}

		//Now we'll need to ANDx these two values together to see if they're both 1
		instruction_t* and_inst = emit_and_instruction(op1_result, op2_result);

		//Now insert these in order. First comes the and instruction, then the final move
		insert_instruction_before_given(and_inst, after_logical_and);

		//Now emit our final move. Let the helper do this in case we have converitng moves
		instruction_t* move_instruction = emit_and_insert_move_instruction(logical_and->operands.oir.assignee, and_inst->operands.x86.destination_register, after_logical_and, INSERTION_ORDER_BEFORE);

		//We no longer need the logical and statement
		delete_statement(logical_and);

		//Reconstruct the window starting at the final move
		reconstruct_window(window, move_instruction);

	//Otherwise we are specifically doing a floating point logical and
	} else {
		//Hold onto what the floating point type is
		generic_type_t* operand_type = logical_and->operands.oir.operand1->type;

		/**
		 * For all of our holders here, we have a unique case. We need the op1/op2
		 * results to be 1 byte for the setp instructions, and we'll need our
		 * cmovX holders to be at least 2 bytes. We will achieve this by using
		 * variable copying here. Whatever our end variable size is it does 
		 * not matter to us
		 */
		three_addr_var_t* op1_result = emit_temp_var(u8);
		three_addr_var_t* op2_result = emit_temp_var(u8);

		//We'll also need holders for the result of the op1/op2 CMOVNE instructions
		three_addr_var_t* op1_cmovne_result = emit_var_copy(op1_result);
		three_addr_var_t* op2_cmovne_result = emit_var_copy(op2_result);

		//Make the size a u32
		op1_cmovne_result->type = u32;
		op2_cmovne_result->type = u32;

		//This is a "DOUBLE_WORD" sized variable for compliance reasons with the conditional move's limitations
		op1_cmovne_result->variable_size = DOUBLE_WORD;
		op2_cmovne_result->variable_size = DOUBLE_WORD;

		//We'll need something to hold onto the one for us
		three_addr_var_t* one_temporary_holder = emit_temp_var(u32);

		//We'll also need a variable that's been 0'd out to compare with
		three_addr_var_t* zeroed_out_variable = emit_temp_var(operand_type);

		//The first thing that we need is an assignment to 1
		instruction_t* assign_one = emit_constant_move_instruction(one_temporary_holder, emit_direct_integer_or_char_constant(1, one_temporary_holder->type));

		//This goes in after the logical and
		insert_instruction_after_given(assign_one, logical_and);

		//Emit the PXOR instruction to get 0
		instruction_t* clear_instruction = emit_sse_register_clear_instruction(zeroed_out_variable);

		//We'll put this right after the logical and
		insert_instruction_after_given(clear_instruction, assign_one);
		
		//Now compare the op1 against 0 using FP comparison
		instruction_t* op1_comparison = emit_float_comparison_instruction(logical_and->operands.oir.operand1, zeroed_out_variable, TRUE);

		//This goes right after the clear instruction
		insert_instruction_after_given(op1_comparison, clear_instruction);

		//Following that, we'll need our setp instruction
		instruction_t* op1_setp = emit_setp_instruction(op1_result, op1_comparison->operands.oir.assignee);

		//Throw this in after the comparison
		insert_instruction_after_given(op1_setp, op1_comparison);

		//Following this, we'll need our conditional move to take place
		instruction_t* op1_conditional_move = emit_cmovX_instruction(op1_cmovne_result, one_temporary_holder, NOT_EQUALS, FALSE);

		//This goes in after the setP
		insert_instruction_after_given(op1_conditional_move, op1_setp);
		
		//Now compare the op2 against 0 using FP comparison
		instruction_t* op2_comparison = emit_float_comparison_instruction(logical_and->operands.oir.operand2, zeroed_out_variable, TRUE);

		//This goes right after the op1 conditional move 
		insert_instruction_after_given(op2_comparison, op1_conditional_move);

		//Following that, we'll need our setp instruction
		instruction_t* op2_setp = emit_setp_instruction(op2_result, op2_comparison->operands.oir.assignee);

		//Throw this in after the comparison for op2
		insert_instruction_after_given(op2_setp, op2_comparison);

		//Following this, we'll need our conditional move to take place
		instruction_t* op2_conditional_move = emit_cmovX_instruction(op2_cmovne_result, one_temporary_holder, NOT_EQUALS, FALSE);

		//This goes in after the setP
		insert_instruction_after_given(op2_conditional_move, op2_setp);

		//Emit the loigcal and, the final result is in the op1_setp
		instruction_t* final_and = emit_and_instruction(op1_setp->operands.x86.destination_register, op2_setp->operands.x86.destination_register);

		//This goes after the conditional move
		insert_instruction_after_given(final_and, op2_conditional_move);

		//And we need one final assignment into the destination
		instruction_t* final_assignment = emit_and_insert_move_instruction(logical_and->operands.oir.assignee, final_and->operands.x86.destination_register, final_and, INSERTION_ORDER_AFTER);

		//And after all of that, the logical and is now useless to us so we will scrap it
		delete_statement(logical_and);

		//Reconstruct the window starting at the final move
		reconstruct_window(window, final_assignment);
	}
}


/**
 * We can translate a bin op statement a few different ways based on the operand
 *
 * Since binary operations in OIR may be something like: x_1 = z_0 + y_0, we will
 * first need to *expand* them into something like:
 * 	t4 <- z_0
 * 	t4 <- t4 + y_0
 * 	x_1 <- t4
 *
 * This will need to be done on a case by case basis that all relies on what the 
 * binary operation is that we're doing
 *
 * NOTE: We always assume that instruction 1 is the one that we're after
 */
static inline void handle_binary_operation_instruction(instruction_window_t* window){
	//We're looking at the first instruciton
	instruction_t* instruction = window->instruction1;

	//Go based on what we have as the operation
	switch(instruction->op){
		case PLUS:
			handle_addition_instruction(window);
			break;

		case MINUS:
			handle_subtraction_instruction(window);
			break;

		case L_SHIFT:
			handle_left_shift_instruction(window);
			break;

		case R_SHIFT:
			handle_right_shift_instruction(window);
			break;

		case DOUBLE_AND:
			handle_logical_and_instruction(window);
			break;

		case DOUBLE_OR:
			handle_logical_or_instruction(window);
			break;

		case SINGLE_OR:
			handle_bitwise_inclusive_or_instruction(window);
			break;

		case SINGLE_AND:
			handle_bitwise_and_instruction(window);
			break;

		case CARROT:
			handle_bitwise_exclusive_or_instruction(window);
			break;

		case MOD:
			handle_modulus_instruction(window);
			break;

		case STAR:
			handle_multiplication_instruction(window);
			break;

		case F_SLASH:
			handle_division_instruction(window);
			break;

		//All of these instructions require us to use the CMP or CMPQ command
		case DOUBLE_EQUALS:
		case NOT_EQUALS:
		case G_THAN:
		case G_THAN_OR_EQ:
		case L_THAN:
		case L_THAN_OR_EQ:
			handle_cmp_instruction(window);
			break;

		//Hard exit here - this means that nothing is working
		default:
			printf("Fatal internal compiler error: unreachable path hit for binary operation in block .L%d, selection with opcode %s\n",
		  			((basic_block_t*)instruction->block_contained_in)->block_id,
		 			 operator_token_to_string(instruction->op));

			//Print the window for debugging
			print_instruction_window(window);
			exit(1);
	}
}


/**
 * Handle an increment statement
 */
static void handle_inc_instruction(instruction_t* instruction){
	//Determine the size of the variable we need
	variable_size_t size = get_type_size(instruction->operands.oir.assignee->type);

	//If it's a quad word, there's a different instruction to use. Otherwise
	//it's just a regular inc
	switch(size){
		case QUAD_WORD:
			instruction->instruction_type = INCQ;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = INCL;
			break;
		case WORD:
			instruction->instruction_type = INCW;
			break;
		case BYTE:
			instruction->instruction_type = INCB;
			break;
		//We shouldn't get here, but if we do, make it INCQ
		default:
			instruction->instruction_type = INCQ;
			break;
	}

	instruction->operands.x86.source_register1 = instruction->operands.oir.operand1;

	//Set the destination as the assignee
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;
}


/**
 * Handle a decrement statement
 */
static void handle_dec_instruction(instruction_t* instruction){
	//Determine the size of the variable we need
	variable_size_t size = get_type_size(instruction->operands.oir.assignee->type);

	//If it's a quad word, there's a different instruction to use. Otherwise
	//it's just a regular inc
	switch(size){
		case QUAD_WORD:
			instruction->instruction_type = DECQ;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = DECL;
			break;
		case WORD:
			instruction->instruction_type = DECW;
			break;
		case BYTE:
			instruction->instruction_type = DECB;
			break;
		//We shouldn't get here, but if we do, make it INCQ
		default:
			instruction->instruction_type = DECQ;
			break;
	}

	instruction->operands.x86.source_register1 = instruction->operands.oir.operand1;

	//Set the destination as the assignee
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;
}


/**
 * Handle the case where we have a constant to register move. Note that we should not
 * be seeing anything regarding floating point instruction movement here
 */
static void handle_constant_to_register_move_instruction(instruction_t* instruction){
	//Get the size we need first
	variable_size_t size = get_type_size(instruction->operands.oir.assignee->type);

	//Select based on size
	switch(size){
		case BYTE:
			instruction->instruction_type = MOVB;
			break;
		case WORD:
			instruction->instruction_type = MOVW;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = MOVL;
			break;
		case QUAD_WORD:
			instruction->instruction_type = MOVQ;
			break;
		default:
			printf("Fatal internal compiler error: undefined/incorrect variable size detected in constant to register move instruction\n");
			exit(1);
	}
	
	//We've already set the sources, now we set the destination as the assignee
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;
	//Set the source immediate here
	instruction->operands.x86.source_immediate = instruction->operands.oir.constant_operand;
}


/**
 * Handle a lea statement(in the three address code statement form)
 *
 * Lea statements carry their own lea type, so it should be very easy to
 * convert into x86 addressing mode expresssions
 */
static void handle_lea_statement(instruction_t* instruction){
	//Select the size of our variable
	variable_size_t size = get_type_size(instruction->operands.oir.assignee->type);

	//Select the appropriate instruction first
	switch(size){
		case QUAD_WORD:
			instruction->instruction_type = LEAQ;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = LEAL;
			break;
		case BYTE:
		case WORD:
			instruction->instruction_type = LEAW;
			break;
		default:
			break;
	}

	//Get a pointer to this for convenience
	addressing_operands_t* operands = &(instruction->operands.oir.source_address_expression);

	/**
	 * Since the addressing mode is always the same here, we don't need to do any splitting
	 * out by address register. In theory, everything that we have don't want should be NULL
	 * so a blind copy from the OIR section to the x86 section is going to be fine
	 *
	 * We go through a standard Extract-Transform-Load(ETL) process to do this
	 */

	/**
	 * Step 1: Extract all fields(E)
	 */
	three_addr_var_t* destination_register = instruction->operands.oir.assignee;
	three_addr_var_t* address_register1 = operands->address_operand1;
	three_addr_var_t* address_register2 = operands->address_operand2;
	three_addr_var_t* rip_offset_var = operands->rip_offset_var;
	three_addr_const_t* address_offset = operands->address_offset;
	u_int64_t address_multiplier = operands->address_multiplier;
	memory_addressing_mode_t addressing_mode = operands->addressing_mode;


	/**
	 * Step 2: Transform the second address register if a type adjustment is needed(T) 
	 */
	if(address_register1 != NULL && address_register2 != NULL
		&& is_converting_move_required(address_register1->type, address_register2->type) == TRUE){

		//Let the helper emit and insert the move
		address_register2 = create_and_insert_converting_move_instruction(instruction, address_register2, address_register1->type);
	}

	/**
	 * Step 3: Load the finalized values into their needed spots on the x86 version 
	 */
	instruction->operands.x86.destination_register = destination_register;
	instruction->operands.x86.address_register1 = address_register1;
	instruction->operands.x86.address_register2 = address_register2;
	instruction->operands.x86.rip_offset_var = rip_offset_var;
	instruction->operands.x86.address_offset = address_offset;
	instruction->operands.x86.address_multiplier = address_multiplier;
	instruction->operands.x86.addressing_mode = addressing_mode;
}


/**
 * Handle a ret instruction. This will also dynamically
 * insert XOR/PXOR to clear out the error register for us
  */
static inline void handle_ret_instruction(instruction_t* ret_instruction, symtab_function_record_t* function){
	//First let's determine if we need to insert any error clearing or not
	function_type_t* function_type = function->signature->internal_types.function_type;

	//Assign the type and the source register
	ret_instruction->instruction_type = RET;
	ret_instruction->operands.x86.source_register1 = ret_instruction->operands.oir.operand1;

	/**
	 * If this function could raise errors, we need to clear out the
	 * %rdx register before returning. We will tag this
	 * as our second source register inside of the ret statement
	 */
	if(function_type->raises_errors == TRUE){
		//Error register(%RDX)
		three_addr_var_t* error_register = emit_temp_var(i64);

		//We'll need a clear instruction
		instruction_t* clear_instruction = emit_gp_register_clear_instruction(error_register);

		//This goes before the return
		insert_instruction_before_given(clear_instruction, ret_instruction);

		//We're going to flag this as the second source register so we can allocate it properly
		ret_instruction->operands.x86.source_register2 = error_register;
	}
}


/**
 * Raise statements are really just return statements under the hood. In an OIR RET
 * instruction, the first source register is always the %rax value and second is the
 * error(%rdx) value. For a raise instruction, it is important that we always do *something*
 * with %rax. For return by copy functions, we *MUST* populate %rax with the return by copy
 * address that came to us in %rdi. Otherwise, we'll clear it out using xor
 */
static inline void handle_raise_instruction(instruction_t* instruction, symtab_function_record_t* function){
	//Extract for convenience
	function_type_t* function_type = function->signature->internal_types.function_type;

	//These are all RET instructions
	instruction->instruction_type = RET;
	
	/**
	 * If we do not return by copy, then we are fine to just XOR clear out %rax/xmm0. However
	 * if we do return by copy, it is essential that we assign the return by copy variable
	 * (parameter passed to us in %rdi) over to %rax
	 */
	if(function_type->returns_void == FALSE){
		if(function_type->returns_by_copy == FALSE){
			//Hold onto the return register
			three_addr_var_t* return_register;

			/**
			 * Emit either a GP register clear(%rax) or an SSE register clear(%xmm0)
			 */
			if(IS_FLOATING_POINT(function_type->return_type) == FALSE){
				return_register = emit_temp_var(i64);
				instruction_t* clear_rax = emit_gp_register_clear_instruction(return_register);
				insert_instruction_before_given(clear_rax, instruction);

			} else {
				return_register = emit_temp_var(f64);
				instruction_t* clear_xmm0 = emit_sse_register_clear_instruction(return_register);
				insert_instruction_before_given(clear_xmm0, instruction);
			}

			//The return register is always the first source
			instruction->operands.x86.source_register1 = return_register;

		} else {
			//These all have aliases - which we should be using
			symtab_variable_record_t* return_by_copy_alias = function->return_by_copy_variable->alias;

			//Emit an assignment to rax instruction here
			instruction_t* assign_to_rax = emit_and_insert_move_instruction(emit_temp_var(return_by_copy_alias->type_defined_as), 
																			emit_var(return_by_copy_alias),
																			instruction,
																			INSERTION_ORDER_BEFORE);

			//The assignee is our final result
			instruction->operands.x86.source_register1 = assign_to_rax->operands.x86.destination_register;
		}
	}

	//The value that we're raising always comes from op1
	instruction->operands.x86.source_register2 = instruction->operands.oir.operand1;
}


/**
 * If we get to this function, then we know that we're dealing with a branch where
 * we have to account for the possibility of flags like the CF being set by NaN values
 * with float comparison(UCOMISS/UCOMISD/COMISS/COMISD). This will lead to extra jumps
 * being inserted around the partify flag(PF)
 *
 * The key issue here is that UCOMISS/UCOMISD will set the CF=1 when either operand is NaN. Since
 * this flag is relied on for several of our branches, a float operand can lead to a branch being
 * inadvertently taken if an operand is NaN
 *
 * NOTE: this function will return a pointer to the very last instruction(jump to else usually)
 * that it inserted for window reconstruction purposes
 *
 * NOTE: due to the way that branch inversion alone does not account for parity conditionals, we will need 
 * to update the output based on whether or not the original branch was categorized as an inverse branch(jumps
 * to the logical else when the conditional is true) or a regular branch(jumps to the logical if when the
 * conditional is true)
 */
static instruction_t* handle_branch_with_float_parity_consideration(instruction_t* branch_statement){
	/**
	 * Extract the if block, else block, and the block that we're contained in
	 */
	basic_block_t* block_contained_in = branch_statement->block_contained_in;
	basic_block_t* if_block = branch_statement->branch_info.if_block;
	basic_block_t* else_block = branch_statement->branch_info.else_block;
	branch_category_t branch_category = branch_statement->branch_info.branch_category;

	/**
	 * Based on the type of branch we'll go ahead. Float comparison will combine
	 * unsigned branches and signed branches together. For floats there is no difference
	 */
	switch(branch_statement->branch_info.branch_type){
		/**
		 * BRANCH_A/BRANCH_G behaves differently for floating point based on whether
		 * or not our logical if matches our physical if block or not
		 */
		case BRANCH_A:
		case BRANCH_G: {
			/**
			 * For branching above without an inverted branch, we do *NOT* need to add
			 * parity checking because a NaN will set the CF=1, and the branch will go
			 * to the physical else block, which in this normal case is also the logical
			 * else block
			 * 	
			 * Condition(to jump to phyiscal if block): CF == 0 && ZF == 0
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JA);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them in, delete the branch, and give back the very
				 * last instruction that we've added
				 */
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;
			
			/**
			 * For branching above *WITH* an inverted branch, we *DO* need to add parity
			 * checking becasue a we want to consider the NaN as a false path. NaN is not
			 * ever greater than anything else. However, our "false" path here is actually
			 * the physical if block because it is an inverse branch, so we'll want the parity
			 * to take us to the physical if, which is the logical else
			 *
			 * Condition(to jump to phyiscal if block): PF == 1 || (CF == 0 && ZF == 0)
			 */
			} else {
				instruction_t* jump_to_if_parity = emit_jump_instruction_directly(if_block, JP);
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JA);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them in, delete the branch, and give back the very
				 * last instruction that we've added
				 */
				add_statement(block_contained_in, jump_to_if_parity);
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;
			}
		}

		/**
		 * BRANCH_AE/BRANCH_GE behaves differently for floating point based on whether
		 * or not our logical if matches our physical if block or not
		 */
		case BRANCH_AE:
		case BRANCH_GE: {
			/**
			 * For branching *WITHOUT* an inverted branch, we *DO NOT* need to add
			 * a parity check. We want a NaN to go to the logical else, which is also
			 * the physical else in this case, and since a NaN sets CF=1, this branch
			 * goes to the else block already
			 * 	
			 * Condition(to jump to phyiscal if block): CF == 0 
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JAE);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them in, delete the branch, and give back the very
				 * last instruction that we've added
				 */
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;

			/**
			 * For branching with an inverted branch, we *DO* need to add a parity
			 * check that will have us jump to the physical if(logical else in this case).
			 * Since NaN sets CF=1, if we do not have this parity check, a NaN will send
			 * us to the physical else(logical if) in this case
			 *
			 * Condition(jump to physical if block): PF == 1 || CF == 0
			 */
			} else {
				instruction_t* jump_to_if_parity = emit_jump_instruction_directly(if_block, JP);
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JAE);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them in, delete the branch, and give back the very
				 * last instruction that we've added
				 */
				add_statement(block_contained_in, jump_to_if_parity);
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;
			}
		}

		/**
		 * BRANCH_L/BRANCH_B behaves differently for floating point based on whether
		 * or not our logical if matches our physical if block or not
		 */
		case BRANCH_L:
		case BRANCH_B: {
			/**
			 * For branching below without an inverse branch, our logical else matches our
			 * physical else. However, we *DO* still need to add a parity check because
			 * if we have a NaN operand, it will set CF=1, and this would cause us to jump
			 * to the physical if(logical if as well) on a NaN incorrectly. Since the physical
			 * else is our logical else, our parity check will jump to else 
			 *
			 * Condition(to jump to phyiscal if block): PF == 0 && CF == 1
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				instruction_t* jump_to_else_parity = emit_jump_instruction_directly(else_block, JP);
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JB);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them all in, delete the branch and return the last statement
				 */
				add_statement(block_contained_in, jump_to_else_parity);
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;

			/**
			 * For branching below with an inverse branch, our logical else is
			 * our physical if. Since NaN should always take the logical false
			 * path, we need to add a parity jump to the physical if block
			 * to account for the different logic
			 *
			 * Condition(to jump to physical if block): PF == 1 || CF == 1
			 */
			} else {
				instruction_t* jump_to_if_parity = emit_jump_instruction_directly(if_block, JP);
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JB);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them all in, delete the branch and return the last statement
				 */
				add_statement(block_contained_in, jump_to_if_parity);
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;
			}
		}

		/**
		 * BRANCH_L/BRANCH_B behaves differently for floating point based on whether
		 * or not our logical if matches our physical if block or not
		 */
		case BRANCH_LE:
		case BRANCH_BE: {
			/**
			 * For a regular branch, our physical if is also our logical if. For this reason
			 * we'll want any NaN's to jump to the physical else. Since a NaN would set
			 * the CF=1, we will need to add a parity check beforehand that takes us
			 * to the else in the event that the PF is set
			 *
			 * Condition(to jump to phyiscal if block): PF == 0 && (CF == 1 || ZF == 1)
			 */
			if(branch_category == BRANCH_CATEGORY_NORMAL){
				instruction_t* jump_to_else_parity = emit_jump_instruction_directly(else_block, JP);
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JBE);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them all in, delete the branch and return the last statement
				 */
				add_statement(block_contained_in, jump_to_else_parity);
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;

			/**
			 * For an inverse branch, our physical if is our logical else. For this reason
			 * we'll want any NaN's to jump to the physical if. For this reason, we'll
			 * add a parity check right beforehand to account for the NaN case
			 *
			 * Condition(to jump to phyiscal if block): PF == 1 || (CF == 1 || ZF == 1)
			 */
			} else {
				instruction_t* jump_to_if_parity = emit_jump_instruction_directly(if_block, JP);
				instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JBE);
				instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
				jump_to_if->relies_on = branch_statement->relies_on;

				/**
				 * Add them all in, delete the branch and return the last statement
				 */
				add_statement(block_contained_in, jump_to_if_parity);
				add_statement(block_contained_in, jump_to_if);
				add_statement(block_contained_in, jump_to_else);
				delete_statement(branch_statement);
				return jump_to_else;
			}
		}

		/**
		 * For not equals or not zero branches, we do need to do parity checking because we consider
		 * a NaN to never be equal with anything else. In Ollie, NaN != <anything>, so if the parity
		 * flag is set we'll need to jump to the if block. We'll also jump to true if we're not equal.
		 * Since the parity conditions match up for both inverse branching(jump to physical if, logical else)
		 * and normal branching(jump to physical if, logical if), we don't need any special logic for this
		 *
		 * Condition(to jump to phyiscal if block): PF == 1 || ZF == 0
		 */
		case BRANCH_NE:
		case BRANCH_NZ: {
			instruction_t* jump_to_if_parity = emit_jump_instruction_directly(if_block, JP);
			instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JNE);
			instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			jump_to_if->relies_on = branch_statement->relies_on;

			/**
			 * Add them all in, delete the branch and return the last statement
			 */
			add_statement(block_contained_in, jump_to_if_parity);
			add_statement(block_contained_in, jump_to_if);
			add_statement(block_contained_in, jump_to_else);
			delete_statement(branch_statement);
			return jump_to_else;
		}

		/**
		 * For regular equals branches, we need to do parity checking because like with the
		 * not equals case, NaN != <anything>. In the event that we do see the parity flag
		 * checked we'll need to jump to the physical else condition. We'll jump to true if they are
		 * equal. Since the parity conditions match up for both inverse branching(jump to physical else,
		 * logical if) and normal branching(jump to physical else, logical else), we don't need
		 * to add any special logic here
		 *
		 * Condition(to jump to phyiscal if block): PF == 0 && ZF == 1
		 */
		case BRANCH_E:
		case BRANCH_Z: {
			instruction_t* jump_to_else_parity = emit_jump_instruction_directly(else_block, JP);
			instruction_t* jump_to_if = emit_jump_instruction_directly(if_block, JE);
			instruction_t* jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			jump_to_if->relies_on = branch_statement->relies_on;

			/**
			 * Add them all in, delete the branch and return the last statement
			 */
			add_statement(block_contained_in, jump_to_else_parity);
			add_statement(block_contained_in, jump_to_if);
			add_statement(block_contained_in, jump_to_else);
			delete_statement(branch_statement);
			return jump_to_else;
		}

		/**
		 * If we ever get here we panice
		 */
		default: {
			trigger_ice_panic("Unknown branch type hit in float branch lowerer");
			return NULL;
		}
	}
}


/**
 * If we get to this function, then we know that we're dealing with a branch that does not come
 * from a floating point comparison. As such, for this branch, we do not need to do any extra
 * special checking around the parity flag
 *
 * NOTE: this function will return a pointer to the very last instruction(jump to else usually)
 * that it inserted for window reconstruction purposes
 *
 * NOTE: since these branches do not have a parity consideration, branch inversion
 * (BRANCH_CATEGORY_NORMAL vs. BRANCH_CATEGORY_INVERSE) has no bearing here. We are able
 * to flip the branch conditionals with out any additional checks
 */
static instruction_t* handle_branch_without_float_parity_consideration(instruction_t* branch_statement){
	/**
	 * Extract the if and else blocks first before going on
	 */
	basic_block_t* block_contained_in = branch_statement->block_contained_in;
	basic_block_t* if_block = branch_statement->branch_info.if_block;
	basic_block_t* else_block = branch_statement->branch_info.else_block;

	/**
	 * We'll be emitting two jumps - the if and else jump - directly
	 * here. The jump to if is always our conditional jump for these
	 * kinds of branches
	 */
	instruction_t* jump_to_if = NULL;
	instruction_t* jump_to_else = NULL;
	switch(branch_statement->branch_info.branch_type){
		case BRANCH_A: {
			jump_to_if = emit_jump_instruction_directly(if_block, JA);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_AE: {
			jump_to_if = emit_jump_instruction_directly(if_block, JAE);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_B: {
			jump_to_if = emit_jump_instruction_directly(if_block, JB);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_BE: {
			jump_to_if = emit_jump_instruction_directly(if_block, JBE);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_E: {
			jump_to_if = emit_jump_instruction_directly(if_block, JE);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_NE: {
			jump_to_if = emit_jump_instruction_directly(if_block, JNE);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_Z: {
			jump_to_if = emit_jump_instruction_directly(if_block, JZ);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_NZ: {
			jump_to_if = emit_jump_instruction_directly(if_block, JNZ);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_G: {
			jump_to_if = emit_jump_instruction_directly(if_block, JG);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_GE: {
			jump_to_if = emit_jump_instruction_directly(if_block, JGE);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_L: {
			jump_to_if = emit_jump_instruction_directly(if_block, JL);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		case BRANCH_LE: {
			jump_to_if = emit_jump_instruction_directly(if_block, JLE);
			jump_to_else = emit_jump_instruction_directly(else_block, JMP);
			break;
		}

		/**
		 * If we ever hit an unkown branch panic and get out
		 */
		default: {
			trigger_ice_panic("Unknown branch type hit in branch lowerer");
		}
	}

	/**
	 * Copy over the "relies on" field over to the jump-to-if for later use
	 */
	jump_to_if->relies_on = branch_statement->relies_on;

	/**
	 * Add the jump to else and jump to if in in that order, then
	 * delete the old branch statement
	 */
	add_statement(block_contained_in, jump_to_if);
	add_statement(block_contained_in, jump_to_else);
	delete_statement(branch_statement);

	return jump_to_else;
}


/**
 * A branch statement is lowered differently based on whether or not it relies on a floating
 * point comparison or not. This has already been determined for us by the time we get here, and
 * as such we just need to act on it appropriately
 */
static inline void handle_branch_instruction(instruction_window_t* window){
	instruction_t* branch_stmt = window->instruction1;

	/**
	 * Most common case, we do not expect that most things will
	 * be relying on FP comparison. In this case we call out to
	 * the helper that does not consider the parity flag
	 */
	if(branch_stmt->branch_info.branch_derives_from_float_comparison == FALSE){
		instruction_t* final_instruction = handle_branch_without_float_parity_consideration(branch_stmt);
		reconstruct_window(window, final_instruction);
	
	/**
	 * For all other cases, we need to take into consideration the special floating
	 * point comparison possibilities. These lead to different branching strategies
	 * for things like <, <=, == or !=
	 */
	} else {
		instruction_t* final_instruction = handle_branch_with_float_parity_consideration(branch_stmt);
		reconstruct_window(window, final_instruction);
	}
}


/**
 * Handle a function call instruction
 */
static inline void handle_function_call(instruction_t* instruction){
	//This will be a call instruction
	instruction->instruction_type = CALL;

	//The destination register is itself the assignee
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;

	//Grab the error assignee if we have one(or it could be null)
	instruction->operands.x86.destination_register2 = instruction->call_storage.error_assignee;
}


/**
 * Handle a function call instruction
 */
static inline void handle_indirect_function_call(instruction_t* instruction){
	//This will be an indirect call instruction
	instruction->instruction_type = INDIRECT_CALL;

	//In this case, the source register is the function name
	instruction->operands.x86.source_register1 = instruction->operands.oir.operand1;

	//The destination register is itself the assignee
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;

	//Grab the error assignee if we have one(or it could be null)
	instruction->operands.x86.destination_register2 = instruction->call_storage.error_assignee;
}


/**
 * Handle a system call instruction
 */
static inline void handle_system_call(instruction_t* instruction){
	instruction->instruction_type = SYSTEM_CALL;
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;
}


/**
 *	//=========================== Logical Notting =============================
 * Although it may not seem like it, logical not is actually a multiple instruction
 * pattern. Note that logical not can take different forms for GP and SSE registers.
 * This function takes that into account and handles both cases
 *
 * This:
 * t9 <- logical not t9
 *
 * will become
 * test t9, t9
 * sete %al
 * movzx %al, t9
 *
 * In the event that we are being used by a branch, it will just have the test instruction
 * as the set is not needed
 *
 *
 * NOTE: We know that instruction1 is the one that is a logical not instruction if we
 * get here
 */
static void handle_logical_not_instruction(instruction_window_t* window){
	//Let's grab the value out for convenience
	instruction_t* logical_not = window->instruction1;

	//Is this value *exclusively* used by a branch?
	u_int8_t used_by_branch_only = logical_not->operands.oir.assignee->sets_cc;

	/**
	 * Extract the operand and the operand type. The actual type of the operand 
	 * comes from the stored result type, not the operand itself. It is very important
	 * that we use this type, especially for cast expressions
	 */
	three_addr_var_t* operand = logical_not->operands.oir.operand1;
	generic_type_t* operand_type = logical_not->type_storage.result_type;
	if(is_converting_move_required(operand_type, operand->type) == TRUE){
		operand = create_and_insert_converting_move_instruction(logical_not, operand, operand_type);
	}

	/**
	 * Let's alos determine if this is a floating point operation or not
	 */
	u_int8_t is_floating_point = IS_FLOATING_POINT(operand_type);

	/**
	 * This is the most common case - it is *not* being used by a floating
	 * point value
	 */
	if(is_floating_point == FALSE){
		//Emit the test instruction
		instruction_t* test_instruction = emit_direct_test_instruction(operand, operand); 

		//Insert this right before the instruction we have
		insert_instruction_before_given(test_instruction, logical_not);

		/**
		 * If we are just being used by a branch, then the test instruction should
		 * be all that we need. If we are *not* just being used by a branch, then 
		 * we will need more than just the test instruction
		 */
		if(used_by_branch_only == FALSE){
			//Set to 1 if we're zero
			instruction_t* set_if_equal = emit_sete_instruction(logical_not->operands.oir.assignee);

			//Insert this after the test
			insert_instruction_after_given(set_if_equal, test_instruction);

			//This is now useless so get rid of it
			delete_statement(logical_not);

			//Rebuild the window around the last instruction
			reconstruct_window(window, set_if_equal);

		} else {
			//This is just around for bookkeeping, will not be displayed
			test_instruction->operands.oir.assignee = logical_not->operands.oir.assignee;

			//This is now useless so get rid of it
			delete_statement(logical_not);

			//Rebuild the window around the last instruction
			reconstruct_window(window, test_instruction);
		}

	/**
	 * We are inside of a FP logical not:
	 *
	 * Ollie behavior: !(NaN) == 0, NaN is not 0. Because of this, we need to account for the PF
	 * inside of the float logical not in both cases.
	 *
	 * Remember: parity flag(P) is only set if at least one operand is NaN, infinity, -infinity
	 *
	 * No branch:
	 * pxor	%xmm0, %xmm0      <--- wipe out a register(set to 0)
	 * ucomiss	%xmm0, %xmm1  <--- compare our guy with 0
	 * setnp	%al			  <--- set if parity flag is 0(We will get 1 if PF is 0)
	 * movl	$0, %edx		  <--- Grab a 0 param
	 * movzbl	%al, %eax 	  <--- Move the set value(either one or 0) into the result
	 * cmovne	%edx, %eax    <--- Move 0 into the result if the above was not equal: note no prior instructions set CC's(!(non_zero) = 0)
	 *
	 * Detailed explanation: 
	 * First remember:
	 * 	!0 = 1
	 * 	!(non-zero) = 0
	 *
	 * We first grab a register and zero it out. Following that, we compare our desired value with said value. If the parity
	 * flag is not set(remember, parity flag *is* set when we have at least one NaN), then we will move 1 into the result variable. This is because us not seeing
	 * the parity flag set is the first step towards a confirmed 0 value so we will precondition the result register using a 1. Following that, we will move 0 into
	 * the result register *if* we have a not-equal result(ZF = 0). Us having a NE means that our value is *not* zero, so we want a result of 0 in the final output
	 *
	 * With branch:
	 *
	 * pxor	%xmm1, %xmm1 	 <--- wipe out a register
	 * ucomiss	%xmm1, %xmm0 <--- compare our guy with zero
	 * jp	.L23 			 <--- Jump on NaN, because Nan would not be a truthful value(!NaN == 0, NaN is not 0)
	 * je	.L25			 <--- If we do have an equality, we jump to the if(The number is 0, so !0 = 1)
	 */
	} else {
		//This is the variable that we will be comparing against
		three_addr_var_t* comparing_against = emit_temp_var(operand_type);

		//First emit a PXOR instruction to zero out a variable. This is the variable that we will compare against
		instruction_t* pxor_instruction = emit_sse_register_clear_instruction(comparing_against);

		//Insert this before the given instruciton
		insert_instruction_before_given(pxor_instruction, logical_not);

		//Now no matter what we also are going to need an unordered comparison instruction
		instruction_t* unordered_comparison = emit_float_comparison_instruction(comparing_against, operand, TRUE);

		//Insert this in right before the logical not
		insert_instruction_before_given(unordered_comparison, logical_not);

		//We can now delete the logical not entirely
		delete_statement(logical_not);

		//Different dependencies based on whether or not we are being used in a branch
		if(used_by_branch_only == FALSE){
			//We need to know this type size for later
			generic_type_t* destination_type = logical_not->operands.oir.assignee->type;

			//This is purely for bookkeeping
			unordered_comparison->operands.oir.assignee = emit_temp_var(u8);

			//Emit a temp var that is a u8. We need this to "set" in here
			three_addr_var_t* set_variable = emit_temp_var(u8);

			//Now let's add in the setnp instruction
			instruction_t* setnp_instruction = emit_setnp_instruction(set_variable, unordered_comparison->operands.oir.assignee);

			//Insert this right after the unordered comparison
			insert_instruction_after_given(setnp_instruction, unordered_comparison);

			//The original CMOVNE destination/zero assignment destinations. These type sizes may
			//need to be changed for compliance reasons
			three_addr_var_t* cmovne_destination = logical_not->operands.oir.assignee;
			three_addr_var_t* zero_assignment_dest = emit_temp_var(destination_type);

			//Do we need to emit a special kind of assignee here that is 16 bits?
			//If so, we will need to do that now by determining if th
			if(destination_type->type_size <= 8){
				//Emit a carbon copy
				cmovne_destination = emit_var_copy(cmovne_destination);

				//Make the size a u32 for these both
				cmovne_destination->type = u32;
				zero_assignment_dest->type = u32;

				//These are "DOUBLE_WORD" sized variables for compliance reasons with the conditional move's limitations
				cmovne_destination->variable_size = DOUBLE_WORD;
				zero_assignment_dest->variable_size = DOUBLE_WORD;
			}

			//Now let's have a 0 on hand. We need a 0 because unfortunately the conditional move operations
			//do not support immediate values on x86
			instruction_t* zero_assignment = emit_constant_move_instruction(zero_assignment_dest, emit_direct_integer_or_char_constant(0, logical_not->operands.oir.assignee->type));

			//Throw this in right after the set
			insert_instruction_after_given(zero_assignment, setnp_instruction);

			//Now that we've got 0 primed, we can do our set variable move to the destination
			instruction_t* first_move_to_dest = emit_move_instruction(logical_not->operands.oir.assignee, set_variable);

			/**
			 * VERY IMPORTANT - odds are the coalescer would want to remove this first move to dest because
			 * the source and destination do not techincally interfere with one another. We need to stop
			 * this be flagging specifically that it cannot be coalesced at all
			 */
			first_move_to_dest->cannot_be_combined = TRUE;

			//Now add this in after the setnp instruction
			insert_instruction_after_given(first_move_to_dest, zero_assignment);

			//Now we need the final conditional move
			instruction_t* conditional_move_to_dest = emit_cmovX_instruction(cmovne_destination, zero_assignment->operands.x86.destination_register, NOT_EQUALS, FALSE);

			//And finally add this in after the zero assignment
			insert_instruction_after_given(conditional_move_to_dest, first_move_to_dest);

			//Rebuild the entire window around the conditional move
			reconstruct_window(window, conditional_move_to_dest);

		//No new instructions if it actually is a branch, but we still need some bookkeeping
		} else {
			//Set this just for bookkeeping
			unordered_comparison->operands.oir.assignee = logical_not->operands.oir.assignee;

			//Rebuild around the unordered comparison in this case
			reconstruct_window(window, unordered_comparison);
		}
	}
}


/**
 * A setne is a very simple one-to-one mapping
 */
static inline void handle_setne_instruction(instruction_t* instruction){
	//Just set the type and register
	instruction->instruction_type = SETNE;
	instruction->operands.x86.destination_register = instruction->operands.oir.assignee;
}


/**
 * Emit a direct local constant load instruction
 */
static inline instruction_t* emit_local_constant_from_memory_load(generic_type_t* destination_type, local_constant_t* local_constant, u_int8_t use_aligned_load){
	//First we allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Emit the destination variable here
	three_addr_var_t* destination_variable = emit_temp_var(destination_type);

	//Select the move instruction based on our type here
	switch(destination_variable->variable_size){
		case BYTE:
			instruction->instruction_type = MOVB;
			break;
			
		case WORD:
			instruction->instruction_type = MOVW;
			break;

		case DOUBLE_WORD:
			instruction->instruction_type = MOVL;
			break;

		case QUAD_WORD:
			instruction->instruction_type = MOVQ;
			break;

		case SINGLE_PRECISION:
			if(use_aligned_load == FALSE){
				instruction->instruction_type = MOVSS;
			} else {
				instruction->instruction_type = MOVAPS;
			}

			break;

		case DOUBLE_PRECISION:
			if(use_aligned_load == FALSE){
				instruction->instruction_type = MOVSD;
			} else {
				instruction->instruction_type = MOVAPD;
			}

			break;

		/**
		 * The double quad word type should be impossible to reach here so if we do hit it we'll need to fail
		 * out and kill the whole process
		 */
		default:
			fprintf(stderr, "Fatal internal compiler error: unreachable path hit in local constant loader\n");
			exit(1);
	}

	//Destination var is straightforward
	instruction->operands.x86.destination_register = destination_variable;

	//This will be a rip-relative address calculation
	instruction->operands.x86.addressing_mode = ADDRESSING_MODE_RIP_RELATIVE;
	instruction->memory_access_type = READ_FROM_MEMORY;

	//The first address calc will be the instruction pointer
	instruction->operands.x86.address_register1 = instruction_pointer_variable;

	//The local constant variable that we are using
	instruction->operands.x86.rip_offset_var = emit_local_constant_temp_var(local_constant);

	//Give the instruction back
	return instruction;
}


/**
 * Select the given "neg" instruction given the variable size
 */
static inline instruction_type_t select_neg_instruction(variable_size_t size){
	switch(size){
		case QUAD_WORD:
			return NEGQ;

		case DOUBLE_WORD:
			return NEGL;

		case WORD:
			return NEGW;

		case BYTE:
			return NEGB;

		//Panic on any other input
		default:
			trigger_ice_panic("Invalid size for negation instruction");
			return NO_INSTRUCTION_SELECTED;
	}
}


/**
 * Handle a negation instruction. It should be noted that there
 * are 2 different kinds of negation selection processes, one for
 * floating point instructions and one for GP instructions
 *
 * NOTE: It is assumed that the first instruction in the window is the negation
 * instruction
 *
 * For floating point negation, the process is quite simple though it can
 * look obscure from the outside. Really all we are doing is flipping the
 * rightmost bit(MSB). We do this via XORing with a mask that has 1 in the MSB and
 * 0 everywhere else. Doing this will result in the bit flipping to a 0(positive) if it was
 * a 1(negative) and vice versa in the opposite case
 *
 * negation for float: <float_value> ^ 0x80000000
 * negation for double: <double_value> ^ 0x8000000000000000
 */
static void handle_negation_instruction(instruction_window_t* window){
	//Grab this pointer for convenience
	instruction_t* negation_instruction = window->instruction1;

	/**
	 * Extract both operands first
	 */
	three_addr_var_t* assignee = negation_instruction->operands.oir.assignee;
	three_addr_var_t* operand1 = negation_instruction->operands.oir.operand1;

	/**
	 * VERY IMPORTANT - the operand type will always comes from the instruction
	 * itself, *NOT* the given variable. This is especially important to consider
	 * in the event of cast expressions. If a converting move is required, we will
	 * add that now
	 */
	generic_type_t* operand_type = negation_instruction->type_storage.result_type;
	if(is_converting_move_required(operand_type, operand1->type) == TRUE){
		operand1 = create_and_insert_converting_move_instruction(negation_instruction, operand1, operand_type);
	}

	/**
	 * For non-floating point values, we will need to emit a temporary assignment
	 * for the first operand in the event that it is not a temporary variable because
	 * negation will modify the variable inplace.
	 *
	 * Example:
	 *  t4 <- neg x_1
	 * 
	 * Transforms into
	 * movl x_1, t5
	 * negl t5 <--- Assignee is an imaginary t6
	 * movl t6, t4
	 */
	if(IS_FLOATING_POINT(negation_instruction->operands.oir.assignee->type) == FALSE){
		/**
		 * If this is not a temporary variable then we will need to emit and insert
		 * a temp var here
		 */
		if(operand1->variable_type != VARIABLE_TYPE_TEMP){
			instruction_t* temp_assignment = emit_move_instruction(emit_temp_var(operand_type), operand1);
			insert_instruction_before_given(temp_assignment, negation_instruction);

			/**
			 * This now is the first operand
			 */
			operand1 = temp_assignment->operands.x86.destination_register;
		}

		/**
		 * We will always create a new value for the negation assignee as well 
		 * to symbolically represent that it does assign
		 */
		three_addr_var_t* negation_assignee = emit_temp_var(operand_type);

		/**
		 * Fill these values in and select the instruction type
		 */
		negation_instruction->operands.x86.source_register1 = operand1;
		negation_instruction->operands.x86.destination_register = negation_assignee;
		negation_instruction->instruction_type = select_neg_instruction(get_type_size(operand_type));

		/**
		 * Finally emit one last assignment of our negation assignee over to the original assignee
		 * that was given to us in the OIR instruction. This may or may not be coalesced away
		 * by the live range coalescer but we'll want to have this just in case, as the assignee
		 * is technically overwritten
		 */
		instruction_t* final_assignment = emit_move_instruction(assignee, negation_assignee);
		insert_instruction_after_given(final_assignment, negation_instruction);
		reconstruct_window(window, final_assignment);

	/**
	 * For floating point variables we perform negation by XORING the float bit value
	 * with a value that has a 1 as the MSB. This has the effect of flipping the sign
	 * bit and negating
	 *
	 * Example:
	 *  t4 <- neg x_1
	 *
	 * Will become:
	 * movss x_1, t5
	 * movss .LC0(%rip), t6
	 * xorps t6, t5
	 * movss t5, t4
	 */
	} else {
		/**
		 * Before we do anything else, we will first move the first operand into a temporary
		 * holding variable. We do this to avoid clobbering it's value
		 */
		if(operand1->variable_type != VARIABLE_TYPE_TEMP){
			instruction_t* operand_move = emit_move_instruction(emit_temp_var(operand_type), operand1);
			insert_instruction_before_given(operand_move, negation_instruction);

			/**
			 * This destination now is the first operand
			 */
			operand1 = operand_move->operands.x86.destination_register;
		}

		/**
		 * We'll need to get the appropriate local constant loaded that has a 1 in the MSB. This
		 * is what we will use to flip the sign bit
		 */
		three_addr_var_t* loaded_local_constant = NULL;
		switch(get_type_size(operand_type)){
			case DOUBLE_PRECISION: {
				/**
				 * See if we already have the needed local constant. If not we'll need to make it ourselves
				 */
				local_constant_t* local_constant = get_xmm128_local_constant(&(cfg_reference->local_xmm128_constants), 0, 0x8000000000000000);
				if(local_constant == NULL){
					/**
					 * Allocate a local constant with a 1 at the end of the first 64 bits and
					 * add it to the CFG
					 */
					local_constant = xmm128_local_constant_alloc(f64, 0, 0x8000000000000000);
					add_local_constant_to_cfg(cfg_reference, local_constant);
				}

				/**
				 * Emit the load instruction with the aligned load set to true and insert it before the negation
				 */
				instruction_t* local_constant_load_instruction = emit_local_constant_from_memory_load(f64, local_constant, TRUE);
				insert_instruction_before_given(local_constant_load_instruction, negation_instruction);
				loaded_local_constant = local_constant_load_instruction->operands.x86.destination_register;
				break;
			}

			case SINGLE_PRECISION: {
				/**
				 * See if we already have the needed local constant. If not we'll make it ourselves
				 */
				local_constant_t* local_constant = get_xmm128_local_constant(&(cfg_reference->local_xmm128_constants), 0, 0x80000000);
				if(local_constant == NULL){
					/**
					 * Allocate a local constant with a 1 at the end of the 32 bits and add it
					 * to the CFG
					 */
					local_constant = xmm128_local_constant_alloc(f64, 0, 0x80000000);
					add_local_constant_to_cfg(cfg_reference, local_constant);
				}

				/**
				 * Emit the load instruction with the aligned load set to true and insert it before the negation
				 */
				instruction_t* local_constant_load_instruction = emit_local_constant_from_memory_load(f32, local_constant, TRUE);
				insert_instruction_before_given(local_constant_load_instruction, negation_instruction);
				loaded_local_constant = local_constant_load_instruction->operands.x86.destination_register;
				break;
			}

			/**
			 * Anything else here we have to panic
			 */
			default: {
				trigger_ice_panic("Invalid variable size given in float negation selector");
				return;
			}
		}

		/**
		 * Now that we have the local constant and temp var op1 in hand, we can emit the xorpX instruction
		 * now to flip the sign bit
		 */
		instruction_t* xorpX_instruction = emit_direct_xmm_xorpX_instruction(operand1, loaded_local_constant);
		insert_instruction_before_given(xorpX_instruction, negation_instruction);

		/**
		 * The only thing left now is to emit an assignment from the first operand that we've just
		 * negated into the given assignee
		 */
		instruction_t* final_assignment = emit_move_instruction(assignee, operand1);
		insert_instruction_before_given(final_assignment, negation_instruction);

		/**
		 * We can now delete the old negation instruction and rebuild around the final
		 * assignment instruction
		 */
		delete_statement(negation_instruction);
		reconstruct_window(window, final_assignment);
	}
}


/**
 * Convert a three address code bitwise not statement into a notX instruction. Remember
 * that this will only ever be encountered for integer(GP) values
 *
 * Example:
 * t3 <- not x_1
 *
 * Will become:
 * movl x_1, t3
 * notl t3
 */
static void handle_not_instruction(instruction_t* instruction){
	/**
	 * Extract the assignee, operand and operand type
	 */
	three_addr_var_t* assignee = instruction->operands.oir.assignee;
	three_addr_var_t* operand = instruction->operands.oir.operand1;
	generic_type_t* operand_type = instruction->type_storage.result_type;

	/**
	 * There is a chance that we need to emit a converting move here. If that
	 * is the case, then we will insert our converting move right before the
	 * given instruction
	 */
	if(is_converting_move_required(operand_type, operand->type) == TRUE){
		operand = create_and_insert_converting_move_instruction(instruction, operand, operand_type);
	}

	/**
	 * If the operand is still not a temporary variable, we will need to emit
	 * an assignment instruction because the notX commands will modify
	 * the register inplace
	 */
	if(operand->variable_type != VARIABLE_TYPE_TEMP){
		/**
		 * Emit the temp assignment as an x86 movX directly
		 */
		instruction_t* temp_assignment = emit_move_instruction(emit_temp_var(operand_type), operand);
		insert_instruction_before_given(temp_assignment, instruction);

		/**
		 * This now is the operand
		 */
		operand = temp_assignment->operands.x86.destination_register;
	}

	/**
	 * Select the appropriate instruction type given the variable size
	 */
	switch(get_type_size(operand_type)){
		case QUAD_WORD:
			instruction->instruction_type = NOTQ;
			break;
		case DOUBLE_WORD:
			instruction->instruction_type = NOTL;
			break;
		case WORD:
			instruction->instruction_type = NOTW;
			break;
		case BYTE:
			instruction->instruction_type = NOTB;
			break;
		default:
			trigger_ice_panic("Invalid variable size given in bitwise not selector");
			break;
	}

	/**
	 * Update the source and destination registers to be the values that we've provided. 
	 * When the register allocator gets ahold of this, we will be forcing these two into
	 * the same LR. This is due to the way that the notX instruction modifies values
	 * inplace
	 */
	instruction->operands.x86.source_register1 = operand;
	instruction->operands.x86.destination_register = assignee;
}


/**
 * Handle a clear instruction. Based on the variable type this will either end
 * up being a PXOR_CLEAR or and XOR_CLEAR. For XOR_CLEAR we will also use the quad
 * word clearer to knock the whole register out and avoid a category of errors were
 * the upper bits weren't cleared
 */
static inline void handle_clear_instruction(instruction_t* instruction){
	//Get the assignee out
	three_addr_var_t* assignee = instruction->operands.oir.assignee;

	/**
	 * If this is not a floating point type we'll be using the 
	 * XORQ_CLEAR instruction variety
	 */
	if(IS_FLOATING_POINT(assignee->type) == FALSE){
		/**
		 * If the assignee is too small we'll make it a quad
		 * word assignee via copying
		 */
		if(assignee->variable_size != QUAD_WORD){
			assignee = emit_var_copy(assignee);
			assignee->type = u64;
			assignee->variable_size = QUAD_WORD;
		}

		instruction->instruction_type = XORQ_CLEAR;
	
	/**
	 * Otherwise this is a floating point clear so we'll be using
	 * the PXOR_CLEAR for it
	 */
	} else {
		instruction->instruction_type = PXOR_CLEAR;
	}

	//And the destination register is just the assignee
	instruction->operands.x86.destination_register = assignee;
}


/**
 * Emit a register to register converting move instruction directly
 *
 * This bypasses all register allocation entirely
 */
static instruction_t* emit_register_movement_instruction_directly(three_addr_var_t* destination_register, three_addr_var_t* source_register){
	//First allocate it
	instruction_t* move_instruction = calloc(1, sizeof(instruction_t));

	//We know what the source and destination are already
	move_instruction->operands.x86.destination_register = destination_register;
	move_instruction->operands.x86.source_register1 = source_register;

	//Grab the types
	generic_type_t* destination_type = destination_register->type;
	generic_type_t* source_type = source_register->type;

	//Now we will decide what the move instruction is
	move_instruction->instruction_type = select_move_instruction(get_type_size(destination_type), get_type_size(source_type), is_type_signed(destination_type), ALIGNMENT_TYPE_DONT_CARE, NO_MEMORY_ACCESS);

	//Give back the pointer
	return move_instruction;
}


/**
 * Combine an indirect jump address calculation with the indirect jump itself to 
 * minimize the instruction footprint. This is most often used with switch/raise
 * statements
 *
 * NOTE: we assume that the indirect jump is always the first statement
 *
 * NOTE: indirect jumps always have their address operands as the destination operands
 */
static inline void handle_indirect_jump(instruction_window_t* window){
	//Extract it
	instruction_t* indirect_jump_statement = window->instruction1;

	//Set this to be the proper instruction type
	indirect_jump_statement->instruction_type = INDIRECT_JMP;

	//By default the true source is this, but we may need to emit a converting move
	three_addr_var_t* true_source = indirect_jump_statement->operands.oir.destination_address_expression.address_operand2;

	//Extract the type
	generic_type_t* source_type = true_source->type;

	/**
	 * What is the size of this source variable? It needs
	 * to be 32 bits or more to avoid needing a conversion
	 */
	switch(true_source->variable_size){
		//These two mean that we're fine
		case QUAD_WORD:
		case DOUBLE_WORD:
			break;

		//Otherwise, a conversion is required
		default:
			//We use either a u32 or i32 here based on signedness
			source_type = is_type_signed(source_type) ? i32 : u32;

			//Now emit the converting move
			true_source = create_and_insert_converting_move_instruction(indirect_jump_statement, true_source, source_type);
			break;
	}

	//The index register goes in the second address register
	indirect_jump_statement->operands.x86.address_register2 = true_source;
	indirect_jump_statement->operands.x86.address_multiplier = indirect_jump_statement->operands.oir.destination_address_expression.address_multiplier;

	//Reconstruct the window with the indirect jump as the start
	reconstruct_window(window, indirect_jump_statement);
	return;
}


/**
 * In order to know whether or not we can use certain kinds of AVX/SSE instructions, we need to determine
 * whehter or not alignment can be guaranteed for an addressing mode instruction. This is done
 * by seeing whether or not we have a stack pointer as the base address, and what kind of offset
 * we have from there
 */
static inline alignment_type_t is_alignment_guaranteed_for_memory_operation(instruction_t* instruction){
	switch(instruction->operands.x86.addressing_mode){
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY:
			//If this is the stack pointer then we can guarantee alignment
			if(instruction->operands.x86.address_register1 == stack_pointer_variable){
				return ALIGNMENT_TYPE_GUARANTEED;
			} else {
				return ALIGNMENT_TYPE_NOT_GUARANTEED;
			}

			break;

		//If we're just dealing with the offset we can also use that
		case ADDRESSING_MODE_OFFSET_ONLY:
			//If this is the stack pointer we can make guarantees
			if(instruction->operands.x86.address_register1 == stack_pointer_variable){
				//Extract the value
				u_int32_t offset_value = instruction->operands.x86.address_offset->constant_value.signed_integer_constant;

				//If we can mod by 16 then it's aligned, otherwise it's not
				if(offset_value % 16 == 0){
					return ALIGNMENT_TYPE_GUARANTEED;
				} else {
					return ALIGNMENT_TYPE_NOT_GUARANTEED;
				}

			//Otherwise we can't guarantee anything
			} else {
				return ALIGNMENT_TYPE_NOT_GUARANTEED;
			}

			break;

		//Anything else - we can't guarantee anything
		default:
			return ALIGNMENT_TYPE_NOT_GUARANTEED;
	}
}


/**
 * Handle a load instruction. A load instruction is always converted into
 * a garden variety dereferencing move
 *
 * NOTE: We assume that the very fist instruction in this window is what we're after
 */
static void handle_load_instruction(instruction_window_t* window){
	//Extract the load instruction itself
	instruction_t* load_instruction = window->instruction1;

	//Load instructions are always coming out from memory
	load_instruction->memory_access_type = READ_FROM_MEMORY;

	/**
	 * Let the helper deal with everything around the base address/addressing mode for the laod
	 * instruction
	 */
	handle_base_address_and_addressing_mode_for_instruction(load_instruction);

	/**
	 * After we've handled everything around the addressing modes, we will now handle
	 * any/all conversions that are needed for the load instruction's destination type
	 */
	instruction_t* last_instruction = load_instruction;
	instruction_t* pxor_instruction;
	instruction_t* converting_copy_instruction;
	variable_size_t destination_size;
	variable_size_t source_size;
	u_int8_t is_destination_signed;

	/**
	 * For some of our load instructions, the memory alignment is very important. This is
	 * most commonly true when we are doing 16 byte loads during large struct copy operations.
	 * We will invoke a helper to determine whether or not the source memory region is aligned
	 */
	alignment_type_t source_region_alignment = is_alignment_guaranteed_for_memory_operation(load_instruction);

	//By default, assume it's the assignee
	three_addr_var_t* destination_register = load_instruction->operands.oir.assignee;

	//This is always the memory region type
	generic_type_t* memory_region_type = load_instruction->type_storage.memory_read_write_type;

	/**
	 * Is the desired type a 64 bit integer *and* the source type a U32 or I32? If this is the case, then 
	 * movzx functions are actually invalid because x86 processors operating in 64 bit mode automatically
	 * zero pad when 32 bit moves happen
	 */
	if(is_type_32_bit_int(memory_region_type) == TRUE
		&& is_type_unsigned_64_bit(destination_register->type) == TRUE){

		//Duplicate the destination
		three_addr_var_t* type_adjusted_destination = emit_var_copy(destination_register);
		//Fix the type to be 32 bits
		type_adjusted_destination->type = memory_region_type;
		//Be sure to get the size too
		type_adjusted_destination->variable_size = get_type_size(type_adjusted_destination->type);

		//This is the true destination now
		load_instruction->operands.x86.destination_register = type_adjusted_destination;

		//And we need to adjust this to be a MOVL type
		load_instruction->instruction_type = MOVL;

	/**
	 * If we have a case where we are trying to move an 8/16 bit
	 * value into an f32/f64 value, unfortunately no x86-64 instructions
	 * exist to do that conversion. Instead, we'll need to first convert
	 * this value into a 32 bit integer, and then convert that into
	 * a floating point value
	 */
	} else if(is_type_floating_point(destination_register->type)
				&& memory_region_type->type_size <= 2){

		//We will need an intermediary destination to use in the load
		three_addr_var_t* intermediary_destination;

		switch(memory_region_type->basic_type_token){
			//Signed types will use an I32 as the stopgap
			case CHAR:
			case I8:
			case I16:
				//The load instruction's destination will be the intermediary
				intermediary_destination = emit_temp_var(i32);
				load_instruction->operands.x86.destination_register = intermediary_destination;

				//Populate all of these values now
				destination_size = get_type_size(intermediary_destination->type);
				source_size = get_type_size(memory_region_type);
				is_destination_signed = is_type_signed(intermediary_destination->type);

				//Let the helper select for us. We are passing clean as true, since we are coming from memory
				load_instruction->instruction_type = select_move_instruction(destination_size, source_size, is_destination_signed, source_region_alignment, READ_FROM_MEMORY);

				//Since we know that this is a floating point conversion, we will emit the PXOR here
				pxor_instruction = emit_sse_register_clear_instruction(destination_register);

				//Get this in right before the given
				insert_instruction_after_given(pxor_instruction, load_instruction);

				//Now we need to add a separate copy instruction into the true destination
				converting_copy_instruction = emit_register_movement_instruction_directly(load_instruction->operands.oir.assignee, intermediary_destination);

				//This goes right after the pxor 
				insert_instruction_after_given(converting_copy_instruction, pxor_instruction);

				//This now is the last instruction
				last_instruction = converting_copy_instruction;

				break;

			//Unsigned types will use a U32 as the stopgap
			case U8:
			case U16:
				//The load instruction's destination will be the intermediary
				intermediary_destination = emit_temp_var(u32);
				load_instruction->operands.x86.destination_register = intermediary_destination;

				//Populate all of these values now
				destination_size = get_type_size(intermediary_destination->type);
				source_size = get_type_size(memory_region_type);
				is_destination_signed = is_type_signed(intermediary_destination->type);

				//Let the helper select for us. We are passing clean as true, since we are coming from memory
				load_instruction->instruction_type = select_move_instruction(destination_size, source_size, is_destination_signed, source_region_alignment, READ_FROM_MEMORY);

				//Since we know that this is a floating point conversion, we will emit the PXOR here
				pxor_instruction = emit_sse_register_clear_instruction(destination_register);

				//Get this in right before the given
				insert_instruction_after_given(pxor_instruction, load_instruction);

				//Now we need to add a separate copy instruction into the true destination
				converting_copy_instruction = emit_register_movement_instruction_directly(load_instruction->operands.oir.assignee, intermediary_destination);

				//This goes right after the pxor
				insert_instruction_after_given(converting_copy_instruction, pxor_instruction);

				//This now is the last instruction
				last_instruction = converting_copy_instruction;

				break;

			//This should be unreachable
			default:
				break;
		}

	//Otherwise, we just assign the destination to be the destination register
	} else {
		load_instruction->operands.x86.destination_register = destination_register;

		//Populate all of these variables
		destination_size = get_type_size(destination_register->type);
		source_size = get_type_size(memory_region_type);
		is_destination_signed = is_type_signed(destination_register->type);

		//Let the helper select for us. We are passing clean as true, since we are coming from memory
		load_instruction->instruction_type = select_move_instruction(destination_size, source_size, is_destination_signed, source_region_alignment, READ_FROM_MEMORY);

		/**
		 * If we have a conversion instruction that has an SSE destination, we need to emit
		 * a special "pxor" statement beforehand to completely wipe out said register
		 */
		if(is_integer_to_sse_conversion_instruction(load_instruction->instruction_type) == TRUE){
			//We need to completely zero out the destination register here, so we will emit a pxor to do just that
			pxor_instruction = emit_sse_register_clear_instruction(load_instruction->operands.oir.assignee);

			//Get this in right before the given
			insert_instruction_before_given(pxor_instruction, load_instruction);
		}
	}

	//Rebuild the window around the last instruction, whatever that may be
	reconstruct_window(window, last_instruction);
}


/**
 * Handle a store instruction and account for all memory movement possibilities
 * that take place when we do this store instruction
 */
static void handle_store_instruction(instruction_t* store_instruction){
	//We'll need the source and memory write types on hand
	generic_type_t* source_type;
	generic_type_t* destination_type = store_instruction->type_storage.memory_read_write_type;

	//Store instructions are always going to memory
	store_instruction->memory_access_type = WRITE_TO_MEMORY;

	/**
	 * Let the helper deal with everything around the base address/addressing mode for the store
	 * instruction
	 */
	handle_base_address_and_addressing_mode_for_instruction(store_instruction);

	/**
	 * Now that we've handled everything with the addressing operands, we will look to see if we are able
	 * to guarantee alignment for our given memory operation. This will come into play when we select the
	 * type of move instruction
	 */
	alignment_type_t destination_alignment = is_alignment_guaranteed_for_memory_operation(store_instruction);

	/**
	 * All store instructions have what they are actually storing cached inside of the 
	 * very first operand
	 */
	if(store_instruction->operands.oir.operand1 != NULL){
		//Mark that the source type is op1
		source_type = store_instruction->operands.oir.operand1->type;

		/**
		 * Is the desired type a 64 bit integer *and* the source type a U32 or I32? If this is the case, then 
		 * movzx functions are actually invalid because x86 processors operating in 64 bit mode automatically
		 * zero pad when 32 bit moves happen
		 */
		if(is_type_unsigned_64_bit(destination_type) == TRUE 
			&& is_type_32_bit_int(source_type) == TRUE){
			//First we duplicate it
			three_addr_var_t* duplicate_64_bit = emit_var_copy(store_instruction->operands.oir.operand1);

			//Then we give it the type that we want
			duplicate_64_bit->type = destination_type;
			duplicate_64_bit->variable_size = get_type_size(duplicate_64_bit->type);

			//And this will be our source
			store_instruction->operands.x86.source_register1 = duplicate_64_bit;

		/**
		 * If we have a case where we are trying to move an 8/16 bit
		 * value into an f32/f64 value, unfortunately no x86-64 instructions
		 * exist to do that conversion. Instead, we'll need to first convert
		 * this value into a 32 bit integer, and then convert that into
		 * a floating point value
		 */
		} else if(is_type_floating_point(destination_type) == TRUE 
			&& source_type->type_size <= 2){
			//We'll need to type adjust the source & emit a converting move
			three_addr_var_t* type_adjusted_source;
			instruction_t* converting_move;
			instruction_t* second_conversion;
			instruction_t* pxor_instruction;

			//Go based on the source type token
			switch(source_type->basic_type_token){
				//Signed values, we will use an i32
				case CHAR:
				case I8:
				case I16:
					//Move the old value into an i32 slot
					type_adjusted_source = emit_temp_var(i32);
					converting_move = emit_move_instruction(type_adjusted_source, store_instruction->operands.oir.operand1);

					//This goes before our given instruction
					insert_instruction_before_given(converting_move, store_instruction);

					//Final type adjustment here, we don't have any store
					//converting moves so we'll need to do this now
					type_adjusted_source = emit_temp_var(destination_type);

					//Since this is a floating point destination, we need to 0 it out first
					pxor_instruction = emit_sse_register_clear_instruction(type_adjusted_source);

					//Put it in after the converting move
					insert_instruction_after_given(pxor_instruction, converting_move);

					//Emit the second convervsion between to go from an i32 to a float
					second_conversion = emit_move_instruction(type_adjusted_source, converting_move->operands.x86.destination_register);

					//Get this into the block
					insert_instruction_before_given(second_conversion, store_instruction);

					//Finally, the store's source will be this final source varialbe
					store_instruction->operands.x86.source_register1 = second_conversion->operands.x86.destination_register;

					//Once we're here the source type really is now the destination type
					source_type = destination_type;

					break;

				//Unsigned values, we'll use a u32
				case U8:
				case U16:
					//Move the old value into a u32 slot
					type_adjusted_source = emit_temp_var(u32);
					converting_move = emit_move_instruction(type_adjusted_source, store_instruction->operands.oir.operand1);

					//This goes before our given instruction
					insert_instruction_before_given(converting_move, store_instruction);

					//Final type adjustment here, we don't have any store
					//converting moves so we'll need to do this now
					type_adjusted_source = emit_temp_var(destination_type);

					//Since this is a floating point destination, we need to 0 it out first
					pxor_instruction = emit_sse_register_clear_instruction(type_adjusted_source);

					//Put it in after the converting move
					insert_instruction_after_given(pxor_instruction, converting_move);

					//Emit the second convervsion between to go from an i32 to a float
					second_conversion = emit_move_instruction(type_adjusted_source, converting_move->operands.x86.destination_register);

					//Get this into the block
					insert_instruction_before_given(second_conversion, store_instruction);

					//Finally, the store's source will be this final source varialbe
					store_instruction->operands.x86.source_register1 = second_conversion->operands.x86.destination_register;

					//Once we're here the source type really is now the destination type
					source_type = destination_type;

					break;

				//Everything else do nothing
				default:
					break;
			}

		/**
		 * In the event that a converting move is required, we need to insert the converting
		 * move in before the store instruction because x86 assembly does not allow us
		 * to do *to memory* converting moves
		 */
		} else if(is_converting_move_required(destination_type, source_type) == TRUE) {
			//Emit a temp var that is the destination's type
			three_addr_var_t* new_source = emit_temp_var(destination_type);

			//Emit a move instruction where we send the old source(op1) into here
			instruction_t* converting_move = emit_register_movement_instruction_directly(new_source, store_instruction->operands.oir.operand1);
			
			//Insert this *right before* the store
			insert_instruction_before_given(converting_move, store_instruction);

			/**
			 * If we have a conversion instruction that has an SSE destination, we need to emit
			 * a special "pxor" statement beforehand to completely wipe out said register
			 */
			if(is_integer_to_sse_conversion_instruction(converting_move->instruction_type) == TRUE){
				//We need to completely zero out the destination register here, so we will emit a pxor to do just that
				instruction_t* pxor_instruction = emit_sse_register_clear_instruction(new_source);

				//Get this in right before the given
				insert_instruction_before_given(pxor_instruction, converting_move);
			}

			//Now, our source type is the destination's type
			source_type = destination_type;

			//And the source register is the new source, not the old one
			store_instruction->operands.x86.source_register1 = new_source;

		/**
		 * In all other cases, we can just straight assign here
		 */
		} else {
			store_instruction->operands.x86.source_register1 = store_instruction->operands.oir.operand1;
		}

	//If we get here it's a plain copy
	} else {
		//If we get here, we can just use the destination type
		source_type = destination_type;

		//Put this into the immediate source
		store_instruction->operands.x86.source_immediate = store_instruction->operands.oir.constant_operand;
	}

	//Once we've done all the above assignments, we need to determine what our instruction type is. The source here is always clean, we are moving to memory
	store_instruction->instruction_type = select_move_instruction(get_type_size(destination_type), get_type_size(source_type), is_type_signed(destination_type), destination_alignment, WRITE_TO_MEMORY);
}


/**
 * Select the appropriate test statement based on the size
 * of a given GP register
 */
static inline instruction_type_t select_appropriate_test_statement(variable_size_t size){
	switch(size){
		case QUAD_WORD:
			return TESTQ;
		case DOUBLE_WORD:
			return TESTL;
		case WORD:
			return TESTW;
		case BYTE:
			return TESTB;
		//This should never be reached
		default:
			printf("Fatal internal compiler error: unreachable path hit for test statement selector");
			exit(1);
	}
}


/**
 * Handle the "test if not zero" logical instruction. Note that
 * this logic is different for floating point/non-floating
 * point values and that all depends on the op1. We will be looking
 * at the op1 value to determine this
 *
 * NOTE: We assume that the window's instruction1 is the one that we're after
 */
static void handle_test_if_not_zero_instruction(instruction_window_t* window){
	//Grab out what we're really after
	instruction_t* instruction = window->instruction1;

	/**
	 * Extract the operand type. Note that this may be different than
	 * the type of the variable being tested, so we'll emit and insert
	 * a converting move if that's the case
	 */
	generic_type_t* operand_type = instruction->type_storage.result_type;
	three_addr_var_t* operand = instruction->operands.oir.operand1;
	if(is_converting_move_required(operand_type, operand->type) == TRUE){
		operand = create_and_insert_converting_move_instruction(instruction, operand, operand_type);
	}

	//We expect the most common case to be non-floating point
	if(IS_FLOATING_POINT(operand_type) == FALSE){
		//Get the appopriate set statement here
		instruction->instruction_type = select_appropriate_test_statement(operand->variable_size);

		//Op1 is both sourced because we are testing against ourselves
		instruction->operands.x86.source_register1 = operand;
		instruction->operands.x86.source_register2 = operand;
		
		//Rebuild the window around this instruction
		reconstruct_window(window, instruction);
		
	/**
	 * For floating point operations, we need to effectively emit a "test if 0" command here, except we won't
	 * be using a constant. Instead, we can zero out a given XMM register and use that instead
	 */
	} else {
		//Let's first zero out a given XMM register
		three_addr_var_t* zeroed_out = emit_temp_var(operand_type);

		//Emit the PXOR instruction to wipe it out
		instruction_t* pxor_instruction = emit_sse_register_clear_instruction(zeroed_out);

		//Add this in before our statement
		insert_instruction_before_given(pxor_instruction, instruction);

		/**
		 * Now that we have this, we can emit the comparison command. We will
		 * just repurpose the above instruction to do this
		 */
		switch(zeroed_out->variable_size){
			case SINGLE_PRECISION:
				instruction->instruction_type = UCOMISS;
				break;
			
			case DOUBLE_PRECISION:
				instruction->instruction_type = UCOMISD;
				break;

			//This really should be impossible
			default:
				trigger_ice_panic("unreachable path hit in FP test if not zero selector");
				break;
		}

		//Transfer over the old op1
		instruction->operands.x86.source_register1 = operand;

		//And the second source is the register we just zeroed out
		instruction->operands.x86.source_register2 = zeroed_out;
	}
}


/**
 * Handle the OIR stack allocation statement. Under the hood this is really just a subtraction
 */
static inline void handle_stack_allocation_statement(instruction_t* instruction){
	//First thing we'll do is more op1_const over
	instruction->operands.x86.source_immediate = instruction->operands.oir.constant_operand;

	//The destination register is RSP since we are dealing with a stack allocation
	instruction->operands.x86.destination_register = stack_pointer_variable;

	//And change the type to subtraction
	instruction->instruction_type = SUBQ;
}


/**
 * Handle an OIR stack deallocation statement. This is in reality the exact
 * same as a stack allocation statement
 */
static inline void handle_stack_deallocation_statement(instruction_t* instruction){
	//First thing we'll do is more op1_const over
	instruction->operands.x86.source_immediate = instruction->operands.oir.constant_operand;

	//The destination register is RSP since we are dealing with a stack allocation
	instruction->operands.x86.destination_register = stack_pointer_variable;

	//And change the type to subtraction
	instruction->instruction_type = ADDQ;
}


/**
 * Select instructions that follow a singular pattern. This one single pass will run after
 * the pattern selector ran and perform one-to-one mappings on whatever is left.
 */
static void select_instruction_patterns(instruction_window_t* window, symtab_function_record_t* function){
	instruction_t* instruction = window->instruction1;
	switch (instruction->statement_type) {
		case THREE_ADDR_CODE_ASSN_STMT:
			handle_register_movement_instruction(instruction);
			break;
		case THREE_ADDR_CODE_TRUNCATING_ASSN_STMT:
			handle_truncating_assignment_instruction(window);
			break;
		case THREE_ADDR_CODE_CONDITIONAL_MOVEMENT_STMT:
			handle_conditional_movement_statement(window);
			break;
		case THREE_ADDR_CODE_LOGICAL_NOT_STMT:
			handle_logical_not_instruction(window);
			break;
		case THREE_ADDR_CODE_SETNE_STMT:
			handle_setne_instruction(instruction);
			break;
		case THREE_ADDR_CODE_ASSN_CONST_STMT:
			handle_constant_to_register_move_instruction(instruction);
			break;
		case THREE_ADDR_CODE_LEA_STMT:
			handle_lea_statement(instruction);
			break;
		case THREE_ADDR_CODE_IDLE_STMT:
			instruction->instruction_type = NOP;
			break;
		case THREE_ADDR_CODE_RET_STMT:
			handle_ret_instruction(instruction, function);
			break;
		case THREE_ADDR_CODE_RAISE_STMT:
			handle_raise_instruction(instruction, function);
			break;
		case THREE_ADDR_CODE_JUMP_STMT:
			instruction->instruction_type = JMP;
			break;
		case THREE_ADDR_CODE_BRANCH_STMT:
			handle_branch_instruction(window);
			break;
		case THREE_ADDR_CODE_ASM_INLINE_STMT:
			instruction->instruction_type = ASM_INLINE;
			break;
		case THREE_ADDR_CODE_FUNC_CALL:
			handle_function_call(instruction);
			break;
		case THREE_ADDR_CODE_INDIRECT_FUNC_CALL:
			handle_indirect_function_call(instruction);
			break;
		case THREE_ADDR_CODE_SYSTEM_CALL_STMT:
			handle_system_call(instruction);
			break;
		case THREE_ADDR_CODE_INC_STMT:
			handle_inc_instruction(instruction);
			break;
		case THREE_ADDR_CODE_DEC_STMT:
			handle_dec_instruction(instruction);
			break;
		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
		case THREE_ADDR_CODE_BIN_OP_STMT:
			handle_binary_operation_instruction(window);
			break;
		case THREE_ADDR_CODE_PHI_STMT:
			instruction->instruction_type = PHI_FUNCTION;
			break;
		case THREE_ADDR_CODE_NEG_STATEMENT:
			handle_negation_instruction(window);
			break;
		case THREE_ADDR_CODE_BITWISE_NOT_STMT:
			handle_not_instruction(instruction);
			break;
		case THREE_ADDR_CODE_LOAD_STATEMENT:
			handle_load_instruction(window);
			break;
		case THREE_ADDR_CODE_STORE_STATEMENT:
			handle_store_instruction(instruction);
			break;
		case THREE_ADDR_CODE_TEST_IF_NOT_ZERO_STMT:
			handle_test_if_not_zero_instruction(window);
			break;
		case THREE_ADDR_CODE_CLEAR_STMT:
			handle_clear_instruction(instruction);
			break;
		case THREE_ADDR_CODE_STACK_ALLOCATION_STMT:
			handle_stack_allocation_statement(instruction);
			break;
		case THREE_ADDR_CODE_STACK_DEALLOCATION_STMT:
			handle_stack_deallocation_statement(instruction);
			break;
		case THREE_ADDR_CODE_INDIRECT_JUMP_STMT:
			handle_indirect_jump(window);
			break;

		/**
		 * If we get here then we're encountering something that we've never seen
		 * before or was never meant to reach this part of selection. Either way
		 * we fail out
		 */
		default:
			fprintf(stderr, "Fatal internal compiler error: instruction with code %d reached an unreachable path\n", instruction->statement_type);
			exit(1);
	}
}


/**
 * Run through every block and convert each instruction or sequence of instructions
 * from three address code to assembly statements
 */
static void select_instructions(cfg_t* cfg){
	//We will again do instruction selection on a per-function level basis
	for(int32_t i = 0; i < cfg->function_entry_blocks.current_index; i++){
		//Extract the entry
		basic_block_t* function_entry = dynamic_array_get_at(&(cfg->function_entry_blocks), i);

		//Extract the function record too
		symtab_function_record_t* function_record = function_entry->function_defined_in;

		/**
		 * Before we select anything let's do one final use count revamp for this function
		 */
		populate_use_counts_for_function(&(function_record->function_blocks));

		//Save the current block here
		basic_block_t* current = function_entry;

		while(current != NULL){
			//Initialize the sliding window(very basic, more to come)
			instruction_window_t window = initialize_instruction_window(current);

			//Run through the window so long as we are not at the end
			do{
				//Select the instructions
				select_instruction_patterns(&window, function_record);

				//Slide the window
				slide_window(&window);

			//Keep going if we aren't at the end
			} while(window.instruction1 != NULL);

			//Advance the current up
			current = current->direct_successor;
		}
	}
}


/**
 * A function that selects all instructions, via the peephole method. This kind of 
 * operation completely translates the CFG out of a CFG. When done, we have a straight line
 * of code that we print out
 */
void select_all_instructions(compiler_options_t* options, cfg_t* cfg){
	//Grab these general use types first
	double_quad_word = lookup_type_name_only(cfg->type_symtab, "&double_quad_word", NOT_MUTABLE)->type;
	char_pointer = lookup_type_name_only(cfg->type_symtab, "char*", NOT_MUTABLE)->type;
	f64 = lookup_type_name_only(cfg->type_symtab, "f64", NOT_MUTABLE)->type;
	f32 = lookup_type_name_only(cfg->type_symtab, "f32", NOT_MUTABLE)->type;
	u64 = lookup_type_name_only(cfg->type_symtab, "u64", NOT_MUTABLE)->type;
	i64 = lookup_type_name_only(cfg->type_symtab, "i64", NOT_MUTABLE)->type;
	i32 = lookup_type_name_only(cfg->type_symtab, "i32", NOT_MUTABLE)->type;
	u32 = lookup_type_name_only(cfg->type_symtab, "u32", NOT_MUTABLE)->type;
	i16 = lookup_type_name_only(cfg->type_symtab, "i16", NOT_MUTABLE)->type;
	u16 = lookup_type_name_only(cfg->type_symtab, "u16", NOT_MUTABLE)->type;
	u8 = lookup_type_name_only(cfg->type_symtab, "u8", NOT_MUTABLE)->type;

	/**
	 * Allocate the BFS traversal queue for any block ordering. This is reusable
	 * so we don't constantly reallocate memory
	 */
	bfs_traversal_queue = heap_queue_alloc();

	/**
	 * Allocate any of these reusable memory regions that we'll
	 * be using. We do this because it's cheaper to just use
	 * 1 over and over instead of allocating fresh every single
	 * time that we need something
	 */
	value_name_searcher_string = dynamic_string_alloc();
	use_count_tracker = use_count_tracker_alloc(get_current_variable_id());

	//Stash the stack pointer & instruction pointer
	stack_pointer_variable = cfg->stack_pointer;
	instruction_pointer_variable = cfg->instruction_pointer;

	//Store a reference to the CFG as well
	cfg_reference = cfg;

	/**
	 * Our very first step in the instruction selector is to order all of the blocks in one 
	 * straight line. This step is also able to recognize and exploit some early optimizations,
	 * such as when a block ends in a jump to the block right below it 
	 */
	order_all_functions(cfg);

	//Do we need to print intermediate representations?
	u_int8_t print_irs = options->print_irs;

	//We'll first print before we simplify
	if(print_irs == TRUE){
		printf("============================== BEFORE SIMPLIFY ========================================\n");
		print_ordered_blocks(cfg, PRINT_THREE_ADDRESS_CODE);
		printf("============================== AFTER SIMPLIFY ========================================\n");
	}

	/**
	 * Once we've printed, we now need to simplify the operations. OIR already comes in an expanded
	 * format that is used in the optimization phase. Now, we need to take that expanded IR and
	 * recognize any redundant operations, dead values, unnecessary loads, etc.
	 */
	simplify(cfg);

	//If we need to print IRS, we can do so here
	if(print_irs == TRUE){
		print_ordered_blocks(cfg, PRINT_THREE_ADDRESS_CODE);
		printf("============================== AFTER INSTRUCTION SELECTION ========================================\n");
	}

	//Once we're done simplifying, we'll use the same sliding window technique to select instructions.
	select_instructions(cfg);

	//Final IR printing if requested by user
	if(print_irs == TRUE){
		print_ordered_blocks(cfg, PRINT_INSTRUCTION);
	}

	/**
	 * Now we'll deallocate all of the shared memory
	 * regions that we've been using
	 */
	heap_queue_dealloc(&bfs_traversal_queue);
	dynamic_string_dealloc(&value_name_searcher_string);
	use_count_tracker_dealloc(&use_count_tracker);
}
