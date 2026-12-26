/**
 * Author: Jack Robbins
 * This file contains implementations for functions defined in the header file basic_block.h
 */

#include "basic_block.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/**
 * Most normal blocks will rarely exceed 8 predecessors/successors, so this is our default size
 */
#define DEFAULT_EDGE_SET_SIZE 8

/**
 * This global variable defines the current block ID that we have
 * to use for all blocks
 */
u_int32_t current_block_id = 0;

//================================== CFG Edge Set Utility ========================================
/**
 * Allocate a CFG edge set using the default size
 */
edge_set_t edge_set_alloc(){
	/**
	 * Stack allocate an empty edge set
	 */
	edge_set_t set = EMPTY_EDGE_SET;

	/**
	 * Allocate the underlying array and set the other values
	 */
	set.edges = calloc(DEFAULT_EDGE_SET_SIZE, sizeof(cfg_edge_t));
	set.max_index = DEFAULT_EDGE_SET_SIZE;
	set.current_index = 0;
	return set;
}


/**
 * Clone the given edge set into an entirely separate memory region
 */
edge_set_t clone_edge_set(edge_set_t* source){
	edge_set_t set = EMPTY_EDGE_SET;

	/**
	 * First allocate/initialize what is needed
	 */
	set.edges = calloc(source->max_index, sizeof(cfg_edge_t));
	set.max_index = source->max_index;
	set.current_index = source->current_index;
	set.virtual_edge_count = source->virtual_edge_count;

	/**
	 * Then copy everything over and return out
	 */
	memcpy(set.edges, source->edges, source->max_index * sizeof(cfg_edge_t));
	return set;
}


/**
 * Dynamically resize an edge set to accomodate the given index if need be
 */
void edge_set_dynamic_resize_if_needed(edge_set_t* edge_set, int32_t index){
	/**
	 * No need to resize here if we're smaller than the maximum index
	 */
	if(index < edge_set->max_index){
		return;
	}

	/**
	 * Otherwise we need a resize. We will resize to be double the size of
	 * the requested index
	 */
	edge_set->max_index = index * 2;
	edge_set->edges = realloc(edge_set->edges, sizeof(cfg_edge_t) * edge_set->max_index);
}


/**
 * Delete the edge value at the given index inside of the edge set
 */
void edge_set_delete_at_index(edge_set_t* edge_set, int32_t index){
	/**
	 * If we're at or above the current index then this is an impossible
	 * deletion. We will exit silently
	 */
	if(index >= edge_set->current_index){
		return;
	}

	/**
	 * If we're deleting a virtual edge then knock this count down
	 * by 1
	 */
	if(edge_set->edges[index].edge_type == EDGE_TYPE_VIRTUAL){
		(edge_set->virtual_edge_count)--;
	}
	
	/**
	 * Shift every value to the left by one, starting at the given index.
	 * This will overwrite the original value at said index and perform the
	 * deletion
	 */
	for(int32_t i = index; i < edge_set->current_index - 1; i++){
		edge_set->edges[i] = edge_set->edges[i + 1];
	}

	/**
	 * One final thing - the current index is now 1 too high. We'll wipe
	 * out whatever was in the highest spot and decrement that current index
	 */
	edge_set->edges[edge_set->current_index - 1] = EMPTY_CFG_EDGE;
	(edge_set->current_index)--;
}


/**
 * Deallocate a CFG edge set
 */
void edge_set_dealloc(edge_set_t* edge_set){
	/**
	 * Free the underlying edge set array
	 */
	if(edge_set->edges != NULL){
		free(edge_set->edges);
	}

	/**
	 * Zero these out for safety
	 */
	edge_set->edges = NULL;
	edge_set->current_index = 0;
	edge_set->max_index = 0;
}

//================================== CFG Edge Set Utility ========================================

//================================== Basic Block Utilities =======================================
/**
 * A helper function that makes a new block id. This ensures we have an atomically
 * increasing block ID
 */
static inline int32_t get_next_block_id(){
	current_block_id++;
	return current_block_id;
}

/**
 * Create a basic block explicitly using the estimate
 * that comes from the nesting stack that we maintain.
 * 
 * This automates the process of estimating execution
 * frequencies, so long as we are keeping the nesting stack
 * up-to-date
 *
 * The "estimate" flag tells us whether or not the user wants to
 * estimate the block's execution frequency based on a given nesting
 * stack level
 */
basic_block_t* basic_block_alloc(symtab_function_record_t* function_contained_in, nesting_stack_t* nesting_stack, u_int8_t estimate){
	/**
	 * Allocate, add the block ID and default this to normal
	 */
	basic_block_t* created = calloc(1, sizeof(basic_block_t));
	created->block_id = get_next_block_id();
	created->block_type = BLOCK_TYPE_NORMAL;

	/**
	 * What is the estimated execution cost of this block? We will
	 * rely entirely on the nesting stack to do this for us if it
	 * exists properly
	 */
	if(nesting_stack != NULL && estimate == TRUE){
		created->estimated_execution_frequency = get_estimated_execution_frequency_from_nesting_stack(nesting_stack);
	}

	/**
	 * Store what function we're in and add this to the
	 * list of function blocks
	 */
	created->function_defined_in = function_contained_in;
	dynamic_array_add(&(function_contained_in->function_blocks), created);
	return created;
}


/**
 * Allocate a basic block that comes from a user-defined label statement. This will always estimate
 * the execution frequency no matter what
 */
basic_block_t* labeled_block_alloc(symtab_function_record_t* function_contained_in, nesting_stack_t* nesting_stack, symtab_label_record_t* label){
	//Allocate the block
	basic_block_t* created = calloc(1, sizeof(basic_block_t));

	//Put the block ID in even though it is a labeled block
	created->block_id = get_next_block_id(cfg);

	//We'll mark this to indicate that this is a labeled block
	created->block_type = BLOCK_TYPE_LABEL;

	//What is the estimated execution cost of this block? Rely on the nesting stack
	//to do this
	created->estimated_execution_frequency = get_estimated_execution_frequency_from_nesting_stack(&nesting_stack);

	//Let's add in what function this block came from
	created->function_defined_in = current_function;

	/**
	 * We will store the block itself alongside with the label. This
	 * will make lookup/cross reference easier when we have to
	 * match jump statements to labels
	 */
	label->block = created;

	//Add it into the function's block array
	dynamic_array_add(current_function_blocks, created);

	//Give it back
	return created;
}


/**
 * Merge two basic blocks. We always return a pointer to a, b will be deallocated
 *
 * NOTE: we may provide a reference to the variable symtab if we wish to update variable defined in
 * references. However, if we're merging blocks anywhere past the static analyzer, this is irrelevant,
 * so the caller may provide the variable symtab as NULL and it will be ignore
 *
 * IMPORTANT NOTE: ONCE BLOCKS ARE MERGED, BLOCK B IS GONE
 */
basic_block_t* merge_blocks(basic_block_t* a, basic_block_t* b, variable_symtab_t* variable_symtab, dynamic_array_t* function_blocks){
	//If b is null, we just return a
	if(b->leader_statement == NULL){
		return a;
	}

	//What function are we in - will be important for updates
	symtab_function_record_t* function_contained_in = a->function_defined_in;

	/**
	 * Merge entry and exit statements int
	 */
	if(a->exit_statement == NULL){
		a->leader_statement = b->leader_statement;
		a->exit_statement = b->exit_statement;
	} else {
		//Chain the old exit to the start of b
		a->exit_statement->next_statement = b->leader_statement;
		//B's leader is now chained to the xit
		b->leader_statement->previous_statement = a->exit_statement;
		a->exit_statement = b->exit_statement;
	}

	/**
	 * If we're gonna merge two blocks, then they'll share all the same successors and predecessors
	 * Let's merge predecessors first if we have any
	 *
	 * NOTE: at this point we only have real edges, so hardcode the edge type to real
	 */
	for(int32_t i = 0; i < b->predecessors.current_index; i++){
		add_predecessor_only(a, b->predecessors.edges[i].block, EDGE_TYPE_REAL);
	}

	/**
	 * Now merge successors if we have any
	 *
	 * NOTE: at this point we only have real edges, so hardcode the edge type to real
	 */
	for(int32_t i = 0; i < b->successors.current_index; i++){
		add_successor_only(a, b->successors.edges[i].block, EDGE_TYPE_REAL);
	}

	/**
	 * FOR EACH Successor of B, it will have a reference to B as a predecessor.
	 * This is now wrong though. So, for each successor of B, it will need
	 * to have A as predecessor
	 */
	for(int32_t i = 0; i < b->successors.current_index; i++){
		/**
		 * Grab the successor block first
		 */
		basic_block_t* successor_block = b->successors.edges[i].block;

		/**
		 * Now for each of the predecessors that equals b, it needs to now point to A
		 */
		for(int32_t j = 0; j < successor_block->predecessors.current_index; j++){
			/**
			 * If it's pointing to b, it needs to be updated
			 */
			if(successor_block->predecessors.edges[j].block == b){
				successor_block->predecessors.edges[j].block = a;
			}
		}
	}

	//Copy over the block type and terminal type
	if(a->block_type != BLOCK_TYPE_FUNC_ENTRY){
		a->block_type = b->block_type;
	}

	//If b has a jump table, we'll need to add this in as well
	a->jump_table = b->jump_table;
	b->jump_table = NULL;

	/**
	 * For each statement in B, we need to flag that it's
	 * now defined inside of a
	 */
	instruction_t* b_stmt = b->leader_statement;
	while(b_stmt != NULL){
		b_stmt->block_contained_in = a;
		b_stmt = b_stmt->next_statement;
	}

	/**
	 * Perform "block declared in" updates for symtab variables *IF*
	 * we are provided a variable symtab
	 */
	if(variable_symtab != NULL){
		/**
		 * All variables maintain a "block declared in" tag that tells us
		 * where the variable was literally declared by the user. This is
		 * very important to us for mutability checking. Since block B is
		 * now block A, any variables that were declared in B now becom
		 * declared in A. We will crawl all sheafs related to this function
		 * and update any "declared in" tags from B to a
		 */
		for(int32_t i = 0; i < variable_symtab->sheafs.current_index; i++){
			symtab_variable_sheaf_t* sheaf = variable_symtab->sheafs.internal_array[i];

			//Not in the function skip it
			if(sheaf->function_contained_in != function_contained_in){
				continue;
			}

			//Run through the kespace
			for(int32_t j = 0; j < VARIABLE_KEYSPACE; j++){
				//Remember records may be chained
				symtab_variable_record_t* cursor = sheaf->records[j];
				while(cursor != NULL){
					/**
					 * If the cursor was declared in block b, update
					 * it to now point to block a
					 */
					if(cursor->block_declared_in == b){
						cursor->block_declared_in = a;
					}

					//Bump up to the next one
					cursor = cursor->next;
				}
			}
		}
	}

	/**
	 * Since block B is going to be combined with block A, we'll need to update
	 * all phi functions in *EVERY* successor of block B to have edges point
	 * back to block A. If we were to leave phi edges with block B, we would have
	 * invalid references after we free block b
	 */
	for(int32_t i = 0; i < a->successors.current_index; i++){
		cfg_edge_t* successor = get_edge_at_index(&(a->successors), i);

		/**
		 * Run through the starting areas of each successor(that is where all phi
		 * functions will be) and update the phi references to block B to now point
		 * to block a
		 */
		instruction_t* block_cursor = successor->block->leader_statement;
		while(block_cursor != NULL && block_cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
			replace_all_phi_references_with_given_block(&(block_cursor->parameters.phi_parameters), b, a);
			block_cursor = block_cursor->next_statement;
		}
	}
	
	//IMPORTANT--wipe b's statements out
	b->leader_statement = NULL;
	b->exit_statement = NULL;

	//Update the instruction counts
	a->number_of_instructions += b->number_of_instructions;

	/**
	 * Remove this block from the set of all function blocks in the
	 * current function
	 */
	dynamic_array_delete(function_blocks, b);

	//And finally we'll deallocate b
	basic_block_dealloc(b);

	//Give back the pointer to a
	return a;
}


/**
 * Add a statement to the target block, following all standard linked-list protocol
 */
void add_statement(basic_block_t* block, instruction_t* statement){
	/**
	 * Bump the instruction count up by 1 and save what block we're in
	 */
	block->number_of_instructions++;
	statement->block_contained_in = block;

	/**
	 * If this is the first statement in the block we'll set it to be the
	 * entry and exit statements. Otherwise we just tack it onto the end
	 */
	if(block->leader_statement != NULL){
		block->exit_statement->next_statement = statement;
		statement->previous_statement = block->exit_statement;

		block->exit_statement = statement;

	} else {
		block->leader_statement = statement;
		block->exit_statement = statement;
	}
}


/**
 * Remove a statement from the basic block that it's in
 */
void delete_statement(instruction_t* statement){
	basic_block_t* block = statement->block_contained_in;

	/**
	 * Case 1: we're deleting the leader statement
	 */
	if(block->leader_statement == statement){
		/**
		 * Case 1.1: this is the leader statement and also the only statement, we'll
		 * just clear the block out
		 */
		if(block->leader_statement->next_statement == NULL){
			block->leader_statement = NULL;
			block->exit_statement = NULL;

		/**
		 * Case 1.2: it is the leader statement and there is stuff after
		 * it
		 */
		} else {
			block->leader_statement = statement->next_statement;
			block->leader_statement->previous_statement = NULL;
		}

	/**
	 * Case 2: we're deleting the exit statement
	 */
	} else if(block->exit_statement == statement){
		/**
		 * Unlink this from where it came from prior
		 */
		instruction_t* previous = statement->previous_statement;
		previous->next_statement = NULL;

		/**
		 * The prior statement is now the exit statement
		 */
		block->exit_statement = previous;
		
	/**
	 * Case 3: we're deleting and ordinary statement that's just in the
	 * middle of the block
	 */
	} else {
		instruction_t* previous = statement->previous_statement;
		instruction_t* next = statement->next_statement;
		previous->next_statement = next;
		next->previous_statement = previous;
	}

	/**
	 * Remove all of these values now as we're no longer in any block, and
	 * decrement the block's instruction count
	 */
	block->number_of_instructions--;
	statement->previous_statement = NULL;
	statement->next_statement = NULL;
	statement->block_contained_in = NULL;
}


/**
 * Insert an instruction in a block before the given instruction
 */
void insert_instruction_before_given(instruction_t* insertee, instruction_t* given){
	/**
	 * Grab out the block that we're in and update the given to be that block as well.
	 * Also bump our instruction count while we're here
	 */
	basic_block_t* block = given->block_contained_in;
	insertee->block_contained_in = block;
	block->number_of_instructions++;

	/**
	 * Grab out what's before the given statement and 
	 * make that our previous for the insertee
	 */
	instruction_t* before_given = given->previous_statement;
	insertee->previous_statement = before_given;

	/**
	 * If this isn't the leader, it will have a before
	 */
	if(before_given != NULL){
		before_given->next_statement = insertee;

	/**
	 * Otherwise this now is the leader statement
	 */
	} else {
		block->leader_statement = insertee;
	}

	/**
	 * The insertee is before the given, so its next is the given
	 */
	insertee->next_statement = given;
	given->previous_statement = insertee;
}


/**
 * Insert an instruction in a block after the given instruction
 */
void insert_instruction_after_given(instruction_t* insertee, instruction_t* given){
	/**
	 * Grab the block out, update the insertee's block to be
	 * this block, and bump the instruction count
	 */
	basic_block_t* block = given->block_contained_in;
	insertee->block_contained_in = block;
	block->number_of_instructions++;

	/**
	 * Get what comes after the given. The insertee will now
	 * have this after instruction after it
	 */
	instruction_t* after_given = given->next_statement;
	insertee->next_statement = after_given;
	insertee->previous_statement = given;
	given->next_statement = insertee;

	/**
	 * If we're insertting in the middle we'll make
	 * the after instruction's previous statement the
	 * insertee
	 */
	if(after_given != NULL){
		after_given->previous_statement = insertee;

	/**
	 * Otherwise we're at the end so the insertee is
	 * our exit statement
	 */
	} else {
		block->exit_statement = insertee;
	}
}


/**
 * Insert the given instruction as the block's leader statement
 */
void insert_instruction_as_leader(instruction_t* insertee, basic_block_t* block){
	/**
	 * Flag that the insertee is in this given block
	 * and update our instruction count
	 */
	insertee->block_contained_in = block;
	(block->number_of_instructions)++;

	/**
	 * If the block already has a leader statement, we'll just
	 * update this insertee to chain into it
	 */
	if(block->leader_statement != NULL){
		insertee->next_statement = block->leader_statement;
		block->leader_statement->previous_statement = insertee;

		block->leader_statement = insertee;
	
	/**
	 * Otherwise there is no existing leader, so we'll just make
	 * this the leader and the exit statement
	 */
	} else {
		insertee->previous_statement = NULL;
		insertee->next_statement = NULL;

		block->leader_statement = insertee;
		block->exit_statement = insertee;
	}
}


/**
 * Print a block with OIR inside of it
 */
void print_OIR_block(FILE* fl, basic_block_t* block, emit_dominance_frontier_selection_t print_df){
	/**
	 * If this is some kind of switch block, we first print the jump table
	 */
	if(block->jump_table != NULL){
		print_jump_table(fl, block->jump_table);
	}

	/**
	 * If it's not a function block print the number. Otherwise we need
	 * the function name
	 */
	if(block->block_type != BLOCK_TYPE_FUNC_ENTRY){
		fprintf(fl, ".L%d", block->block_id);
	} else {
		fprintf(fl, "%s", block->function_defined_in->func_name.string);
	}

	/**
	 * Print out all variables that are "used before definition"
	 */
	if(block->used_before_definition.current_index != 0){
		printf("(");
		for(int32_t i = 0; i < block->used_before_definition.current_index; i++){
			print_variable(stdout, block->used_before_definition.internal_array[i], PRINTING_VAR_BLOCK_HEADER);

			if(i != block->used_before_definition.current_index - 1){
				printf(", ");
			}
		}
		printf(")");
	}

	printf(":\n");

	/**
	 * Now the estimated execution frequency
	 */
	printf("Estimated Execution Frequency: %d\n", block->estimated_execution_frequency);

	/**
	 * Print out all predecessors
	 */
	printf("Predecessors: {");
	for(int32_t i = 0; i < block->predecessors.current_index; i++){
		cfg_edge_t* edge = get_edge_at_index(&(block->predecessors), i);
		print_cfg_edge_no_stylization(fl, edge);

		if(i != block->predecessors.current_index - 1){
			printf(", ");
		}
	}
	printf("}\n");

	/**
	 * Now print out all successor edges
	 */
	printf("Successors: {");
	for(int32_t i = 0; i < block->successors.current_index; i++){
		cfg_edge_t* edge = get_edge_at_index(&(block->successors), i);
		print_cfg_edge_no_stylization(fl, edge);

		if(i != block->successors.current_index - 1){
			printf(", ");
		}
	}
	printf("}\n");

	/**
	 * Print out all assigned variables if any exist
	 */
	if(block->assigned_variables.current_index != 0){
		printf("Assigned: (");
		for(int32_t i = 0; i < block->assigned_variables.current_index; i++){
			print_variable(stdout, block->assigned_variables.internal_array[i], PRINTING_VAR_BLOCK_HEADER);

			//If it isn't the very last one, we need a comma
			if(i != block->assigned_variables.current_index - 1){
				printf(", ");
			}
		}
		printf(")\n");
	}

	/**
	 * Print LIVE_IN variables if we have any
	 */
	if(block->live_in.internal_array != NULL){
		printf("LIVE_IN: (");
		for(int32_t i = 0; i < block->live_in.current_index; i++){
			print_variable(stdout, block->live_in.internal_array[i], PRINTING_VAR_BLOCK_HEADER);

			//If it isn't the very last one, print out a comma
			if(i != block->live_in.current_index - 1){
				printf(", ");
			}
		}
		printf(")\n");
	}

	/**
	 * Print LIVE_OUT variables if we have any
	 */
	if(block->live_out.internal_array != NULL){
		printf("LIVE_OUT: (");
		for(int32_t i = 0; i < block->live_out.current_index; i++){
			print_variable(stdout, block->live_out.internal_array[i], PRINTING_VAR_BLOCK_HEADER);

			//If it isn't the very last one, print out a comma
			if(i != block->live_out.current_index - 1){
				printf(", ");
			}
		}
		printf(")\n");
	}

	/**
	 * Print out the dominance frontier if we're in DEBUG mode
	 */
	if(print_df == EMIT_DOMINANCE_FRONTIER && block->dominance_frontier.internal_array != NULL){
		printf("Dominance frontier: {");
		for(int32_t i = 0; i < block->dominance_frontier.current_index; i++){
			basic_block_t* printing_block = block->dominance_frontier.internal_array[i];

			//Print the block's ID or the function name
			if(printing_block->block_type == BLOCK_TYPE_FUNC_ENTRY){
				printf("%s", printing_block->function_defined_in->func_name.string);
			} else {
				printf(".L%d", printing_block->block_id);
			}

			//If it isn't the very last one, we need a comma
			if(i != block->dominance_frontier.current_index - 1){
				printf(", ");
			}
		}
		printf("}\n");
	}
	//
	/**
	 * Print out the reverse dominance frontier if we're in DEBUG mode
	 */
	if(print_df == EMIT_DOMINANCE_FRONTIER && block->reverse_dominance_frontier.internal_array != NULL){
		printf("Reverse Dominance frontier: {");
		for(int32_t i = 0; i < block->reverse_dominance_frontier.current_index; i++){
			basic_block_t* printing_block = block->reverse_dominance_frontier.internal_array[i];

			//Print the block's ID or the function name
			if(printing_block->block_type == BLOCK_TYPE_FUNC_ENTRY){
				printf("%s", printing_block->function_defined_in->func_name.string);
			} else {
				printf(".L%d", printing_block->block_id);
			}

			//If it isn't the very last one, we need a comma
			if(i != block->reverse_dominance_frontier.current_index - 1){
				printf(", ");
			}
		}
		printf("}\n");
	}

	/**
	 * Now run through and print out every statement in order
	 */
	instruction_t* cursor = block->leader_statement;
	while(cursor != NULL){
		print_three_addr_code_stmt(fl, cursor);
		cursor = cursor->next_statement;
	}

	/**
	 * Newline for extra spacing
	 */
	printf("\n");
}


/**
 * Print a block with OIR instructions inside of it
 */
void print_ordered_block(FILE* fl, basic_block_t* block, instruction_printing_mode_t mode){
	/**
	 * If this is some kind of switch block, we first print the jump table
	 */
	if(block->jump_table != NULL){
		print_jump_table(stdout, block->jump_table);
	}

	if(block->block_type != BLOCK_TYPE_FUNC_ENTRY){
		fprintf(fl,".L%d:\n", block->block_id);
	} else {
		fprintf(fl, "%s:\n", block->function_defined_in->func_name.string);
		print_passed_parameter_stack_data_area(&(block->function_defined_in->stack_passed_parameters));
		print_local_stack_data_area(&(block->function_defined_in->local_stack));
	}

	/**
	 * Run through all of these and print them out in instruction mode
	 */
	instruction_t* cursor = block->leader_statement;
	while(cursor != NULL){
		if(mode == PRINT_THREE_ADDRESS_CODE){
			print_three_addr_code_stmt(fl, cursor);
		} else {
			print_instruction(fl, cursor, PRINTING_VAR_IN_INSTRUCTION);
		}

		cursor = cursor->next_statement;
	}

	fprintf(fl, "\n");
}


/**
 * Print out the instructions in a block with their live ranges
 */
void print_block_with_live_ranges(FILE* fl, basic_block_t* block){
	/**
	 * If this is some kind of switch block, we first print the jump table
	 */
	if(block->jump_table != NULL){
		print_jump_table(fl, block->jump_table);
	}

	/**
	 * For function entry blocks, we'll print the stack data area(s) if applicable
	 * and the function name. Otherwise, we'll just print out the block id
	 */
	if(block->block_type != BLOCK_TYPE_FUNC_ENTRY){
		fprintf(fl, ".L%d:\n", block->block_id);
	} else {
		fprintf(fl, "%s:\n", block->function_defined_in->func_name.string);
		print_passed_parameter_stack_data_area(&(block->function_defined_in->stack_passed_parameters));
		print_local_stack_data_area(&(block->function_defined_in->local_stack));
	}

	/**
	 * Print out all live ranges that were assigned in this block
	 */
	if(block->assigned_variables.internal_array != NULL){
		fprintf(fl, "Assigned: (");
		for(int32_t i = 0; i < block->assigned_variables.current_index; i++){
			print_live_range(fl, dynamic_array_get_at(&(block->assigned_variables), i));

			//If it isn't the very last one, we need a comma
			if(i != block->assigned_variables.current_index - 1){
				fprintf(fl, ", ");
			}
		}
		fprintf(fl, ")\n");
	}

	/**
	 * Print all live ranges that were used before definition
	 */
	if(block->used_before_definition.internal_array != NULL){
		fprintf(fl, "Used: (");
		for(int32_t i = 0; i < block->used_before_definition.current_index; i++){
			print_live_range(fl, dynamic_array_get_at(&(block->used_before_definition), i));

			//If it isn't the very last one, we need a comma
			if(i != block->used_before_definition.current_index - 1){
				fprintf(fl, ", ");
			}
		}
		fprintf(fl, ")\n");
	}

	/**
	 * Print all live ranges that are considered LIVE_IN
	 */
	if(block->live_in.internal_array != NULL){
		fprintf(fl, "LIVE IN: (");
		for(int32_t i = 0; i < block->live_in.current_index; i++){
			print_live_range(fl, dynamic_array_get_at(&(block->live_in), i));

			//If it isn't the very last one, we need a comma
			if(i != block->live_in.current_index - 1){
				fprintf(fl, ", ");
			}
		}
		fprintf(fl, ")\n");
	}

	/**
	 * Print all live ranges that are considered LIVE_OUT
	 */
	if(block->live_out.internal_array != NULL){
		fprintf(fl, "LIVE OUT: (");
		for(int32_t i = 0; i < block->live_out.current_index; i++){
			print_live_range(fl, dynamic_array_get_at(&(block->live_out), i));

			//If it isn't the very last one, we need a comma
			if(i != block->live_out.current_index - 1){
				fprintf(fl, ", ");
			}
		}
		fprintf(fl, ")\n");
	}

	/**
	 * Display all predecessors
	 */
	if(block->predecessors.edges != NULL){
		fprintf(fl, "Predecessors: (");
		for(int32_t i = 0; i < block->predecessors.current_index; i++){
			print_cfg_edge_no_stylization(fl, get_edge_at_index(&(block->predecessors), i));

			//If it isn't the very last one, we need a comma
			if(i != block->predecessors.current_index - 1){
				fprintf(fl, ", ");
			}
		}

		fprintf(fl, ")\n");
	}

	/**
	 * Print all successors
	 */
	if(block->successors.edges != NULL){
		fprintf(fl, "Successors: (");
		for(int32_t i = 0; i < block->successors.current_index; i++){
			print_cfg_edge_no_stylization(fl, get_edge_at_index(&(block->successors), i));

			//If it isn't the very last one, we need a comma
			if(i != block->successors.current_index - 1){
				fprintf(fl, ", ");
			}
		}

		fprintf(fl, ")\n");
	}

	/**
	 * Print out all instructions that are *NOT* phi functions
	 */
	instruction_t* cursor = block->leader_statement;
	while(cursor != NULL){
		if(cursor->instruction_type != PHI_FUNCTION){
			print_instruction(fl, cursor, PRINTING_LIVE_RANGES);
		}

		cursor = cursor->next_statement;
	}

	fprintf(fl, "\n");
}


/**
 * Print a block and the instructions in it with registers
 */
void print_block_with_registers(FILE* fl, basic_block_t* block){
	/**
	 * Print out the jump table if one exists
	 */
	if(block->jump_table != NULL){
		print_jump_table(fl, block->jump_table);
	}

	/**
	 * If we have a function entry block then print out the stack data areas. Otherwise
	 * just print out the block ID
	 */
	if(block->block_type != BLOCK_TYPE_FUNC_ENTRY){
		fprintf(fl, ".L%d:\n", block->block_id);
	} else {
		fprintf(fl, "%s:\n", block->function_defined_in->func_name.string);
		print_passed_parameter_stack_data_area(&(block->function_defined_in->stack_passed_parameters));
		print_local_stack_data_area(&(block->function_defined_in->local_stack));
	}

	/**
	 * Run through the block and print everything that
	 * is not a phi function
	 */
	instruction_t* cursor = block->leader_statement;
	while(cursor != NULL){
		if(cursor->instruction_type != PHI_FUNCTION){
			print_instruction(fl, cursor, PRINTING_REGISTERS);
		}

		cursor = cursor->next_statement;
	}

	printf("\n");
}


/**
 * Utility for deallocating a basic block
 */
void basic_block_dealloc(basic_block_t* block){
	//Just in case
	if(block == NULL){
		printf("ERROR: Attempt to deallocate a null block");
		exit(1);
	}

	//Deallocate the live variable array
	if(block->used_before_definition.internal_array != NULL){
		dynamic_array_dealloc(&(block->used_before_definition));
	}

	//Deallocate the assigned variable array
	if(block->assigned_variables.internal_array != NULL){
		dynamic_array_dealloc(&(block->assigned_variables));
	}

	//Deallocate the domninance frontier
	if(block->dominance_frontier.internal_array != NULL){
		dynamic_array_dealloc(&(block->dominance_frontier));
	}

	//Deallocate the reverse dominance frontier
	if(block->reverse_dominance_frontier.internal_array != NULL){
		dynamic_array_dealloc(&(block->reverse_dominance_frontier));
	}

	//Deallocate the dominator children frontier
	if(block->dominator_children.internal_array != NULL){
		dynamic_array_dealloc(&(block->dominator_children));
	}

	//Deallocate the liveness sets
	if(block->live_out.internal_array != NULL){
		dynamic_array_dealloc(&(block->live_out));
	}

	if(block->live_in.internal_array != NULL){
		dynamic_array_dealloc(&(block->live_in));
	}

	/**
	 * Deallocate both of the edge sets
	 */
	edge_set_dealloc(&(block->predecessors));
	edge_set_dealloc(&(block->successors));

	//If this is a switch statement entry block, then it will have a jump table
	if(block->jump_table != NULL){
		jump_table_dealloc(block->jump_table);
	}

	//Otherwise its fine so
	free(block);
}

//================================== Basic Block Utilities =======================================
