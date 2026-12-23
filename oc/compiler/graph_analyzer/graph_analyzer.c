/**
 * Author: Jack Robbins
 * This C file contains the implementations for APIs defined inside of the header file
 * of the same name
 */

#include "graph_analyzer.h"
#include <stdint.h>
#include <sys/types.h>

/**
 * Our "invalid" Lengauer-Tarjan DFS num is -1(sentinel value)
 */
#define LT_UNNUMBERED (-1)

/**
 * Run through an entire array of function blocks and reset the status for
 * every single one. We assume that the caller knows what they are doing, and
 * that the blocks inside of the array are really the correct blocks
 */
static inline void reset_visit_status_for_function(dynamic_array_t* function_blocks){
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* current = dynamic_array_get_at(function_blocks, i);
		current->visited = FALSE;
	}
}


/**
 * This simple helper will go through and print SCCs for debugging
 */
static inline void print_strongly_connected_components(FILE* fl, dynamic_array_t* strongly_connected_components){
	fprintf(fl, "===================== Strongly Connected Components =========================\n");
	for(int32_t i = 0; i < strongly_connected_components->current_index; i++){
		dynamic_array_t* scc = dynamic_array_get_at(strongly_connected_components, i);

		fprintf(fl, "{");
		for(int32_t j = 0; j < scc->current_index; j++){
			basic_block_t* block = dynamic_array_get_at(scc, j);
			if(block->block_type != BLOCK_TYPE_FUNC_ENTRY){
				fprintf(fl, ".L%d", block->block_id);
			} else {
				fprintf(fl, "%s", block->function_defined_in->func_name.string);
			}

			if(j != scc->current_index - 1){
				fprintf(fl, ", ");
			}
		}
		fprintf(fl, "}\n");
	}

	fprintf(fl, "===================== Strongly Connected Components =========================\n");
}


/**
 * Perform a DFS reachability traversal based on this block
 * We use the "visited" flag to represent reachable/unreachable
 *
 * This function is recursive
 *
 * NOTE: This function should only be called using the REAL CFG. It does
 * not distinguish virtual edges
 */
static void dfs_flag_block_reachability_rec(basic_block_t* block){
	/**
	 * This has been dealt with so we do not need to reconsider it
	 */
	if(block->visited == TRUE){
		return;
	}

	//It is reachable
	block->visited = TRUE;

	/**
	 * For each of the successors recursively flag as reachable
	 */
	for(int32_t i = 0; i < block->successors.current_index; i++){
		dfs_flag_block_reachability_rec(get_edge_at_index(&(block->successors), i)->block);
	}
}


/**
 * Delete all blocks that are not reachable from the function entry blocks. To do this, 
 * we will perform a DFS from the function block and flag every block that can be reached. 
 * Follwoing that, if we see that there are any blocks with a value of (-1), then we delete
 * them because they cannot be reached from the function entry
 *
 * Here we will hijack the visited flag and use it to mean reachable(TRUE) or unreachable(FALSE)
 *
 * Algorithm remove unreachable blocks:
 * 	for each block B:
 * 		reset the visited flag to false
 *
 * 	perform DFS reachability starting at the function entry(see above)
 *
 * 	for each block B in the function:
 * 		if B is not flagged as reachable then:
 * 			perform phi function management
 * 			delete B
 *
 * This function returns TRUE if there was at least one unreachable block found
 *
 * NOTE: we should only be deleting unreachable blocks in the REAL cfg. The virtual CFG should
 * not be used for this
 */
u_int8_t delete_all_unreachable_blocks(basic_block_t* function_entry, dynamic_array_t* function_blocks){
	/**
	 * Did we do any block deletion? By default assume that we did not
	 */
	u_int8_t deleted_blocks = FALSE;

	/**
	 * For each block reset visited flag to false
	 */
	reset_visit_status_for_function(function_blocks);

	/**
	 * Now invoke the flagger to go through, starting at the function entry,
	 * and flag everything that we are able to reach
	 */
	dfs_flag_block_reachability_rec(function_entry);

	//We know the maximum size of how many we'd have to delete so allocate here
	basic_block_t* to_be_deleted[function_blocks->current_index];
	u_int32_t to_be_deleted_next_index = 0;

	/**
	 * Now run through our blocks again. Anything that is not flagged
	 * as reachable is going to be deleted
	 */
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block = function_blocks->internal_array[i];

		/**
		 * Throw it into the temp holding array
		 */
		if(block->visited == FALSE){
			to_be_deleted[to_be_deleted_next_index] = block;
			to_be_deleted_next_index++;

			/**
			 * Flag that we did find at least one block to remove
			 */
			deleted_blocks = TRUE;
		}
	}

	/**
	 * Now we can go through and delete everything that we need to
	 * from the temporary holding array
	 *
	 * For each block that we do delete, we'll need to also remove
	 * it from the successor/predecessor lists of all blocks that 
	 * it is related to
	 */
	for(u_int32_t i = 0; i < to_be_deleted_next_index; i++){
		//Extract the block
		basic_block_t* target = to_be_deleted[i];

		/**
		 * For each predecessor of the target, remove the target as
		 * a successor
		 */
		for(int32_t j = 0; j < target->predecessors.current_index; j++){
			basic_block_t* predecessor = target->predecessors.edges[j].block;
			delete_successor_only(predecessor, target);
		}

		/**
		 * For each successor of the target, remove the target 
		 * as a predecessor. This will also involve removing all 
		 * reference to the target in any phi functions that exist in
		 * the successor
		 */
		for(int32_t j = 0; j < target->successors.current_index; j++){
			basic_block_t* successor = target->successors.edges[j].block;

			/**
			 * Crawl the successor and remove all phi function parameters
			 * that reference this old successor
			 */
			instruction_t* phi_cursor = successor->leader_statement;
			while(phi_cursor != NULL && phi_cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
				/**
				 * Invoke the helper to delete any/all phi parameters with this given block
				 */
				remove_parameter_with_block(&(phi_cursor->parameters.phi_parameters), target);
				phi_cursor = phi_cursor->next_statement;
			}

			/**
			 * Now we can delete the predecessor entirely
			 */
			delete_predecessor_only(successor, target);
		}

		/**
		 * So long as this is *NOT* a function exit block, we will delete it.
		 * We want our function exit block to remain because we'll use it as our synethetic
		 * exit for infinite loop detection
		 */
		if(target->block_type != BLOCK_TYPE_FUNC_EXIT){
			dynamic_array_delete(function_blocks, target);
		}
	}

	/**
	 * Now that we've done the block deletion, we need to go through
	 * and remove all phi functions that have been made "trivial" by our
	 * deletions. This mainly takes the form of phi functions with
	 * one parameter or all of the same parameter
	 */
	remove_all_trivial_phi_functions(function_blocks);

	/**
	 * Give back the boolean flag determining whether or not we deleted anything
	 */
	return deleted_blocks;
}


/**
 * Initialize a block for idom computation. Remember that we may compute the immediate
 * dominators many times as the graph changes, so we *need* to ensure that we wipe
 * the slate clean every time
 */
static inline void initialize_block_for_idom_computation(basic_block_t* block){
	block->dominator_info.ancestor = NULL;
	block->dominator_info.immediate_dominator = NULL;
	block->dominator_info.immediate_postdominator = NULL;
	block->dominator_info.optimal_candidate = NULL;
	block->dominator_info.semidominator_number = LT_UNNUMBERED;
	block->dominator_info.parent = NULL;
	block->dominator_info.dfs_number = LT_UNNUMBERED;

	/**
	 * If we already have a dynamic array we'll just wipe it, otherwise
	 * we've got to allocate
	 */
	if(block->dominator_info.worklist.internal_array != NULL){
		clear_dynamic_array(&(block->dominator_info.worklist));
	} else {
		block->dominator_info.worklist = dynamic_array_alloc();
	}
}


/**
 * Initialize a block for immediate postdominator computation. Remember that we may compute the immediate
 * dominators many times as the graph changes, so we *need* to ensure that we wipe
 * the slate clean every time
 *
 * NOTE: this *must* be used for ipdom calculation because it does not clear the IDOM
 */
static inline void initialize_block_for_ipdom_computation(basic_block_t* block){
	block->dominator_info.ancestor = NULL;
	block->dominator_info.immediate_postdominator = NULL;
	block->dominator_info.optimal_candidate = NULL;
	block->dominator_info.semidominator_number = LT_UNNUMBERED;
	block->dominator_info.parent = NULL;
	block->dominator_info.dfs_number = LT_UNNUMBERED;

	/**
	 * If we already have a dynamic array we'll just wipe it, otherwise
	 * we've got to allocate
	 */
	if(block->dominator_info.worklist.internal_array != NULL){
		clear_dynamic_array(&(block->dominator_info.worklist));
	} else {
		block->dominator_info.worklist = dynamic_array_alloc();
	}
}


/**
 * Perform the immediate dominator DFS traversal for a given
 * block. This traversal will assign the block it's given DFS
 * number, and will perform bookkeeping for the semidominator,
 * union-find ancestor, and label.
 *
 * The entire point of the DFS traversal is to assign every value
 * a DFS number. This DFS number will tell us how many hops away from the 
 * root node we are
 *
 * The main important mapping that we care about here is DFS number to basic block
 * because the semidominator set stores DFS numbers
 *
 * This function is recursive. The caller should only invoke this on the parent of the
 * entire graph(i.e. the function entry) and let it do the rest
 *
 * Procedure IDOM_DFS(block b):
 * 	b->dfs_number = current dfs number
 * 	number_to_vertex[current dfs number] = block
 * 	b->semidominator = current dfs number
 * 	b->label = b
 * 	b->ancestor = NULL
 *
 * 	current_dfs_number++
 *
 * 	foreach successor s of b:
 * 		if b->dfs_number == -1:
 * 			s->parent = b
 * 			IDOM_DFS(s)
 */
static void dfs_number_block(basic_block_t* block, basic_block_t** dfs_number_to_vertex_mapping, int32_t* current_dfs_number){
	//Assign this to be the current DFS number
	block->dominator_info.dfs_number = *current_dfs_number;

	//We'll also have a reverse mapping from number to block
	dfs_number_to_vertex_mapping[*current_dfs_number] = block;

	//Initialize the semidominator number to be this
	block->dominator_info.semidominator_number = *current_dfs_number;

	//By default our optimal candidate so far is just this block
	block->dominator_info.optimal_candidate = block;

	//As of right now we don't have a union-find ancestor so just make it NULL
	block->dominator_info.ancestor = NULL;

	//Bump the current number up
	(*current_dfs_number)++;

	/**
	 * Now for every successor of this block, we need to perform
	 * a DFS and do the parent bookkeeping
	 */
	for(int32_t i = 0; i < block->successors.current_index; i++){
		basic_block_t* successor = get_edge_at_index(&(block->successors), i)->block;

		/**
		 * If our successor does not yet have a DFS number, then we'll need to 
		 * give it one now
		 */
		if(successor->dominator_info.dfs_number == LT_UNNUMBERED){
			//Simple parent is just this block
			successor->dominator_info.parent = block;

			//Recursively call out to have this block populated
			dfs_number_block(successor, dfs_number_to_vertex_mapping, current_dfs_number);
		}
	}
}


/**
 * Perform the immediate postdominator DFS traversal for a given
 * block. This traversal will assign the block it's given reverse DFS
 * number, and will perform bookkeeping for the semipostdominator,
 * union-find postdominator ancestor, and label.
 *
 * The entire point of the reverse DFS traversal is to assign every value
 * a reverse DFS number. This reverse DFS number will tell us how many hops away from the 
 * exit node we are
 *
 * The main important mapping that we care about here is reverse DFS number to basic block
 * because the semidominator set stores DFS numbers
 *
 * This function is recursive. The caller should only invoke this on the parent of the
 * entire graph(i.e. the function entry) and let it do the rest
 *
 * Procedure IDOM_REVERSE_DFS(block b):
 * 	b->dfs_number = current dfs number
 * 	number_to_vertex[current dfs number] = block
 * 	b->semidominator = current dfs number
 * 	b->label = b
 * 	b->ancestor = NULL
 *
 * 	current_dfs_number++
 *
 * 	foreach predecessor p of b:
 * 		if b->dfs_number == -1:
 * 			p->parent = b
 * 			IDOM_REVERSE_DFS(p)
 */
static void reverse_dfs_number_block(basic_block_t* block, basic_block_t** reverse_dfs_number_to_vertex_mapping, int32_t* current_reverse_dfs_number){
	//Assign this to be the current DFS number
	block->dominator_info.dfs_number = *current_reverse_dfs_number;

	//We'll also have a reverse mapping from number to block
	reverse_dfs_number_to_vertex_mapping[*current_reverse_dfs_number] = block;

	//Initialize the semidominator number to be this
	block->dominator_info.semidominator_number = *current_reverse_dfs_number;

	//By default our optimal candidate so far is just this block
	block->dominator_info.optimal_candidate = block;

	//As of right now we don't have a union-find ancestor so just make it NULL
	block->dominator_info.ancestor = NULL;

	//Bump the current number up
	(*current_reverse_dfs_number)++;

	/**
	 * Now for every predecessor of this block, we need to perform
	 * a reverse DFS and do the parent bookkeeping
	 */
	for(int32_t i = 0; i < block->predecessors.current_index; i++){
		basic_block_t* predecessor = get_edge_at_index(&(block->predecessors), i)->block;

		/**
		 * If our predecessor does not yet have a DFS number, then we'll need to 
		 * give it one now
		 */
		if(predecessor->dominator_info.dfs_number == LT_UNNUMBERED){
			//Simple parent is just this block
			predecessor->dominator_info.parent = block;

			//Recursively call out to have this block populated
			reverse_dfs_number_block(predecessor, reverse_dfs_number_to_vertex_mapping, current_reverse_dfs_number);
		}
	}
}


/**
 * Idea of the path_compression:
 * """
 * 	walk from the block towards the root of the tree recursively
 *
 * 	while walking:
 * 		remember the node on our path with the smallest semidominator
 *
 * 	rewire the ancestor pointers so that our next walk is shorter
 * """
 *  
 * It helps to imagine this as us taking a block, recursively compressing
 * everything above it, and then doing two things: updating the block's "label"
 * which cache's the best semidominator candidate along the path from the block
 * to the root *and* compressing this block's path to the root by replacing it's
 * ancestor pointer with the ancestor of its ancestor
 *
 *
 * Algorithm path_compression(block)
 * 	if block has no ancestor:
 * 		return
 *
 * 	if block's ancestor has no ancestor:
 * 		return
 *
 * 	path_compression(ancestor)
 *
 * 	if(ancestor's cahced semidom number < block's cached semidom number){
 * 		replace block's cached semidom with the ancestors
 * 	}
 *
 * 	set block's ancestor to be its ancestor's ancestor(path compression)
 *
 * This is reusable for immediate dominator and immediate postdominator
 * calculation, it's just context-dependant as to what the ancestor is
 *
 * NOTE: This is a recursive function
 */
static void path_compression(basic_block_t* block){
	//Extract the current ancestor for our block
	basic_block_t* ancestor = block->dominator_info.ancestor;

	/**
	 * Base case 1: we have no ancestor so we bail out
	 */
	if(ancestor == NULL){
		return;
	}

	/**
	 * Base case 2: the ancestor itself has no ancestor, so we
	 * also bail out
	 */
	if(ancestor->dominator_info.ancestor == NULL){
		return;
	}

	/**
	 * Recursively compress the ancestor. We can think
	 * of this as collapsing everything higher than us
	 * recursively until we get down to this block
	 */
	path_compression(ancestor);

	/**
	 * Extract two values:
	 * 	The ancestor holds onto what we consider to be the "best" semidominator on our path as of right now
	 * 	The block contains what it believes the "best" semidominator is
	 *
	 * 	If the ancestor has a "better"(smaller DFS number) semidominator, then we will replace
	 * 	what the block thinks is the the best candidate with what we know the best semidominator
	 * 	candidate to be 
	 *
	 * This is how we "remember" what the best semidominator candidate is along our path for use down 
	 * the road
	 */
	int32_t ancestor_semidominator = ancestor->dominator_info.optimal_candidate->dominator_info.semidominator_number;
	int32_t block_semidominator = block->dominator_info.optimal_candidate->dominator_info.semidominator_number;

	if(ancestor_semidominator < block_semidominator){
		block->dominator_info.optimal_candidate = ancestor->dominator_info.optimal_candidate;
	}

	/**
	 * Path compression: Update the block's current ancestor with
	 * what comes before this ancestor. This makes all future
	 * walks between the block and it's ancestor much shorter
	 */
	block->dominator_info.ancestor = ancestor->dominator_info.ancestor;
}


/**
 * Evaluate does the following: given a block b, return the node on b's
 * current ancestor path that has the smallest semidominator
 *
 * Our path compression helper stores the "best_semi" pointer for exactly
 * this reason
 *
 * This is reusable for immediate dominator and immediate postdominator
 * calculation, it's just context-dependant as to what the ancestor is
 */
static inline basic_block_t* evaluate(basic_block_t* block){
	/**
	 * If we have no ancestor then path compression is useless
	 * anyways, we'll just return our current best guess
	 */
	if(block->dominator_info.ancestor == NULL){
		return block->dominator_info.optimal_candidate;
	}

	/**
	 * Run the path compressor to walk the graph towards the root
	 * and update our best semidominator
	 */
	path_compression(block);

	//Give back the optimal candidate that we've found during compression
	return block->dominator_info.optimal_candidate;
}


/**
 * Simple helper to link the union-find ancestor to it's descendant
 *
 * This is reusable for immediate dominator and immediate postdominator
 * calculation, it's just context-dependant as to what the ancestor is
 */
static inline void link_ancestor(basic_block_t* ancestor, basic_block_t* descendant){
	descendant->dominator_info.ancestor = ancestor;
}


/**
 * NOTE: This function operates on an entire function-level CFG, with the entry block
 * passed in. It will compute the immediate dominator for every single node in the
 * CFG in one run
 *
 * The immediate dominator of a vertex v, denoted IDOM(v), is the unique strict dominator
 * of v that is closest to v in the dominator tree
 *
 * For example:
 * 			A
 * 		  /   \
 * 		 B	   C
 *		  \	  /
 *		    D
 *		    |
 *		    E
 *
 * Even though E is dominated by A, D and E, it's immediate dominator is D because
 * it is the closes strict dominator
 *
 * The Ollie Compiler uses a version of the Lengauer-Tarjan algorithm to compute
 * immediate dominators, given just one node
 *
 * General idea:
 *  
 *  1. Perform a DFS to assign a DFS number to each block
 *  2. Iterate over DFS in reverse to:
 *  		 a. compute the semidominator sets
 *  		 b. compute the tentative immediate dominator
 *
 *  4. Perform one final pass to repair non-trivial cases(where IDOM != semidominator)
 *
 * The DFS numbers are very important because we need to map semidominators to DFS numbers for lookup speed
 *
 *
 * procedure LT_IDOM(entry, block_set):
 * 	foreach block:
 * 		clear the block's dominator info
 *
 * 	dfs_number_block(entry)
 *
 *  foreach block w in reverse DFS order:
 * 		foreach predecessor p of the block:
 * 			if predecessor has an unreachable DFS number:
 * 				continue
 *
 * 			declare candidate
 *
 * 			if p's DFS num < w's dfs num:
 * 				candidate = p
 * 			else:
 * 				candidate = evaluate(p)
 *
 * 			if candidate's semi # < w's semi #:
 * 				replace w's semi # with the candidate's
 *
 * 		add block into it's semidominator's bucket
 *
 * 		get the parent of block
 *
 *		link_ancestor(parent, block)
 *
 *		foreach block b in the parent's bucket:
 *			candidate = evaluate(b)
 *
 *			if candidate.semi # < b.semi #:
 *				set b's IDOM to be candidate
 *			else:
 *				set b's IDOM to be parent
 *
 *	foreach block b:
 *		if b's IDOM == b's semidominator:
 *			set b's IDOM to be IDOM(IDOM(b))
 *
 * Property: Every node *except* the entry node has exactly one immediate dominator
 *
 * NOTE: IMMEDIATE DOMINATORS MUST NEVER CONSIDER VIRTUAL EDGES
 */
static void compute_immediate_dominators(basic_block_t* function_entry_block, dynamic_array_t* function_blocks){
	//The number of blocks is static
	const int32_t number_of_blocks = function_blocks->current_index;

	/**
	 * Wipe every block's existing dominator info completely clean
	 */
	for(int32_t i = 0; i < number_of_blocks; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);
		initialize_block_for_idom_computation(block);
	}

	/**
	 * Run the DFS numbering algorithm to populate
	 * the DFS numbers for every block. This also
	 * initializes the "label", semidominator, and ancestor. This
	 * helper recursively does the whole thing so all that we
	 * need to do is call it and pass in the entry
	 *
	 * NOTE: While we could use C's VLA allocation to make this a stack array, we don't
	 * know how big a function can get and we don't want to risk it. Using calloc()
	 * here is much safer with more blocks and it's not much more expensive
	 */
	int32_t current_dfs_number = 0;
	basic_block_t** dfs_number_to_vertex_mapping = calloc(number_of_blocks, sizeof(basic_block_t*));
	dfs_number_block(function_entry_block, dfs_number_to_vertex_mapping, &current_dfs_number);

	/**
	 * Now that we have the DFS numbers in place, we will run through
	 * the blocks in reverse DFS order so that we are dealing with
	 * the deepest blocks first
	 */
	for(int32_t i = current_dfs_number - 1; i > 0; i--){
		//Extract the block that we're working on
		basic_block_t* working_block = dfs_number_to_vertex_mapping[i];

		/**
		 * Compute the semidominators for each given block. Remember that semidominators
		 * are the earliest DFS ancestor that can "almost" dominate a given block
		 */
		for(int32_t j = 0; j < working_block->predecessors.current_index; j++){
			//Our semidominator candidate
			basic_block_t* candidate = NULL;
			basic_block_t* predecessor = get_edge_at_index(&(working_block->predecessors), j)->block;

			/**
			 * Just something to account for - if this is somehow unreachable
			 * we skip ahead. This in theory should never happen but we don't
			 * want to go down this road if it does so best to be safe
			 */
			if(predecessor->dominator_info.dfs_number == LT_UNNUMBERED){
				continue;
			}

			/**
			 * If the predecessor's DFS number is higher up(smaller number) than the working block's,
			 * then the predecessor is going to be our candidate for this. Otherwise, we'll
			 * run evaluate on the predecessor which will walk the graph, compress the path,
			 * and return what it thinks the best semidominator is
			 */
			if(predecessor->dominator_info.dfs_number < working_block->dominator_info.dfs_number){
				candidate = predecessor;
			} else {
				candidate = evaluate(predecessor);
			}
			
			/**
			 * If this candidate has a superior(lower DFS numbered) semidominator, then we will
			 * replace the one that we currently have in the working block with it's number
			 */
			if(candidate->dominator_info.semidominator_number < working_block->dominator_info.semidominator_number){
				working_block->dominator_info.semidominator_number = candidate->dominator_info.semidominator_number;
			}
		}

		/**
		 * Now that we have what we think is the best semidominator number stored, we will
		 * add the working block into our processing bucket for this given semidominator block.
		 * First we'll need to use the DFS number to block mapping to get the actual semidominator
		 */
		basic_block_t* semidominator = dfs_number_to_vertex_mapping[working_block->dominator_info.semidominator_number];

		/**
		 * Add the working block into the semidominator's worklist
		 *
		 * Remember: the "worklist" of the semidominator "x" contains all blocks
		 * whose semidominator is "x"
		 */
		dynamic_array_add(&(semidominator->dominator_info.worklist), working_block);

		//We'll need the parent p of this block going forward
		basic_block_t* dominator_parent = working_block->dominator_info.parent;

		/**
		 * The parent of the working block is it's union-find ancestor
		 */
		link_ancestor(dominator_parent, working_block);

		/**
		 * By the time we've reached here, we have enough information
		 * to determine the *potential* IDOMs for all node's whose semidominator
		 * is our working block's parent.
		 *
		 * The worklist is essentially a deferred work queue that allows our algorithm
		 * to postpone any/all IDOM processing until the ancestor structure
		 * has enough info to make the decision
		 *
		 * Our core theory when processing a bucket is: The immediate
		 * dominator of a block is either it's semidominator *or* some
		 * dominator above said semidominator. *At this moment, we do
		 * not know which one it is*. This is why a final correction pass is
		 * needed after this. This only computes a provisional(or potential/best guess)
		 * IDOM
		 */
		dynamic_array_t* parent_worklist = &(dominator_parent->dominator_info.worklist);
		for(int32_t k = 0; k < parent_worklist->current_index; k++){
			/**
			 * Extract our bucket block and use evaluate to perform path compression
			 * and get compute the smallest semidominator number along this path
			 */
			basic_block_t* semidominated_block = dynamic_array_get_at(parent_worklist, k);
			basic_block_t* candidate = evaluate(semidominated_block);

			/**
			 * If the candidate post evaluation has a smaller semidominator number than
			 * the bucket block, we will set the candidate as this block's IDOM. Otherwise,
			 * we will set this block's IDOM to be the parent block
			 */
			if(candidate->dominator_info.semidominator_number < semidominated_block->dominator_info.semidominator_number){
				semidominated_block->dominator_info.immediate_dominator = candidate;
			} else {
				semidominated_block->dominator_info.immediate_dominator = dominator_parent;
			}
		}

		//Clear out the bucket now that we've processed
		clear_dynamic_array(parent_worklist);
	}

	/**
	 * Even though we've processed every block, we still need a correction
	 * pass here.
	 *
	 * Lengauer-Tarjan proves:
	 * 	if idom(v) != semi(v):
	 * 		idom(v) = idom(idom(v))
	 *
	 * In other words: "If the candidate is not the semidominator, then the true
	 * immediate dominator is the immediate dominator of the candidate"
	 */
	for(int32_t i = 1; i < current_dfs_number; i++){
		//Get the block to work on
		basic_block_t* working_block = dfs_number_to_vertex_mapping[i];

		//Extract this block's semidominator
		basic_block_t* semidominator = dfs_number_to_vertex_mapping[working_block->dominator_info.semidominator_number];

		/**
		 * If the IDOM is not the semidominator, then the real IDOM is
		 * the immediate dominator of said candidate
		 */
		if(working_block->dominator_info.immediate_dominator != semidominator){
			working_block->dominator_info.immediate_dominator = working_block->dominator_info.immediate_dominator->dominator_info.immediate_dominator;
		}
	}

	//The function entry block itself never has an immediate dominator
	function_entry_block->dominator_info.immediate_dominator = NULL;

	//We're done with this now so release it
	free(dfs_number_to_vertex_mapping);
}



/**
 * NOTE: This function operates on an entire function-level CFG, with the entry block
 * passed in. It will compute the immediate dominator for every single node in the
 * CFG in one run
 *
 * The immediate postdominator of a vertex v, denoted IPDOM(v), is the unique strict postdominator
 * of v that is closest to v in the postdominator tree
 *
 * For example:
 * 			A
 * 		  /   \
 * 		 B	   C
 *		  \	  /
 *		    D
 *		    |
 *		    F
 *		    |
 *		    E
 *
 * The immediate postdominator of A is D, because D is the closest Node that A
 * must pass through to reach the exit
 *
 * The Ollie Compiler uses a version of the Lengauer-Tarjan algorithm to compute
 * immediate postdominators, given just one node
 *
 * General idea:
 *  
 *  1. Perform a reverse DFS(pred = succ) to assign a reverse DFS number to each block
 *  2. Iterate over reverse DFS in reverse to:
 *  		 a. compute the semipostdominator sets
 *  		 b. compute the tentative immediate postdominator
 *
 *  4. Perform one final pass to repair non-trivial cases(where IPDOM != semipostdominator)
 *
 * The reverse DFS numbers are very important because we map semipostdominators to reverse DFS numbers for lookup speed
 *
 * procedure LT_IPDOM(entry, block_set):
 * 	foreach block:
 * 		clear the block's dominator info
 *
 * 	reverse_dfs_number_block(entry)
 *
 *  foreach block w in reverse of reverse DFS order:
 * 		foreach successor s of the block:
 * 			if s has an unreachable DFS number:
 * 				continue
 *
 * 			declare candidate
 *
 * 			if s's DFS num < w's dfs num:
 * 				candidate = s
 * 			else:
 * 				candidate = evaluate(s)
 *
 * 			if candidate's semi # < w's semi #:
 * 				replace w's semi # with the candidate's
 *
 * 		add block into it's semidominator's bucket
 *
 * 		get the parent of block
 *
 *		link_ancestor(parent, block)
 *
 *		foreach block b in the parent's bucket:
 *			candidate = evaluate(b)
 *
 *			if candidate.semi # < b.semi #:
 *				set b's IPDOM to be candidate
 *			else:
 *				set b's IPDOM to be parent
 *
 *	foreach block b:
 *		if b's IPDOM == b's semipostdominator:
 *			set b's IPDOM to be IPDOM(IPDOM(b))
 *
 * Property: Every node *except* the entry node has exactly one immediate dominator
 */
static void compute_immediate_postdominators(basic_block_t* function_exit_block, dynamic_array_t* function_blocks){
	//Extract the number of blocks that we have 
	const int32_t number_of_blocks = function_blocks->current_index;

	/**
	 * The first thing that we need to do is initialize every block for IPDOM calculation
	 */
	for(int32_t i = 0; i < number_of_blocks; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);
		initialize_block_for_ipdom_computation(block);
	}

	/**
	 * Let the reverse DFS numbering algorithm recursively give
	 * every block a reverse DFS number. We'll need this number 
	 * for later parts of the algorithm because the higher the number,
	 * the farther away from the exit node of the graph that we are
	 *
	 * The reverse DFS numbering algorithm also initializes the parent,
	 * ancestor and "best candidate" fields, though these will be expanded
	 * more upon later
	 */
	int32_t current_reverse_dfs_number = 0;
	basic_block_t** reverse_dfs_number_to_vertex_mapping = calloc(number_of_blocks, sizeof(basic_block_t*));
	reverse_dfs_number_block(function_exit_block, reverse_dfs_number_to_vertex_mapping, &current_reverse_dfs_number);

	/**
	 * Work our way through the graph from top to bottom(reverse traversal
	 * of the reverse DFS numbers will do this for us)
	 */
	for(int32_t i = current_reverse_dfs_number - 1; i > 0; i--){
		//Extract the block from our mapping
		basic_block_t* working_block = reverse_dfs_number_to_vertex_mapping[i];

		/**
		 * Run through all of this block's successors to compute the semipostdominators.
		 * Remember that a semipostdominator is a block that just barely does not postdominate
		 * this one
		 */
		for(int32_t j = 0; j < working_block->successors.current_index; j++){
			//Our semipostdominator candidate
			basic_block_t* candidate;
			basic_block_t* successor = get_edge_at_index(&(working_block->successors), j)->block;

			/**
			 * Rare case but something we will account for just to be safe - we will
			 * skip a block if it has an unreachable DFS number
			 */
			if(successor->dominator_info.dfs_number == LT_UNNUMBERED){
				continue;
			}

			/**
			 * If the successor has a smaller reverse DFS number than the working block, than
			 * the successor is our candidate. Otherwise, we will find our candidate by running
			 * the union-find + path compression algorihtm on the successor
			 */
			if(successor->dominator_info.dfs_number < working_block->dominator_info.dfs_number){
				candidate = successor;
			} else {
				candidate = evaluate(successor);
			}

			/**
			 * If the candidate has a smaller(more optimal) semipostdominator number, then we will
			 * replace the current semipostdominator number of our current working block with this
			 * candidate
			 */
			if(candidate->dominator_info.semidominator_number < working_block->dominator_info.semidominator_number){
				working_block->dominator_info.semidominator_number = candidate->dominator_info.semidominator_number;
			}
		}

		/**
		 * Now that we've found our best semipostdominator candidate, we are going to add this block
		 * into said semipostdominators "worklist" that we'll use for deferred processing when
		 * the time comes
		 */
		basic_block_t* semipostdominator = reverse_dfs_number_to_vertex_mapping[working_block->dominator_info.semidominator_number];
		dynamic_array_add(&(semipostdominator->dominator_info.worklist), working_block);

		//We'll need the postdominator parent p of this block going forward
		basic_block_t* postdominator_parent = working_block->dominator_info.parent;

		/**
		 * The parent of the working block is it's union-find ancestor
		 */
		link_ancestor(postdominator_parent, working_block);

		/**
		 * By the time we've reached here, we have enough information
		 * to determine the *potential* IPDOMs for all node's whose semipostdominator
		 * is our working block's parent.
		 *
		 * The worklist is essentially a deferred work queue that allows our algorithm
		 * to postpone any/all IPDOM processing until the ancestor structure
		 * has enough info to make the decision
		 *
		 * Our core theory when processing a bucket is: The immediate
		 * dominator of a block is either it's semipostdominator *or* some
		 * dominator above said semipostdominator. *At this moment, we do
		 * not know which one it is*. This is why a final correction pass is
		 * needed after this. This only computes a provisional(or potential/best guess)
		 * IPDOM
		 */
		dynamic_array_t* parent_worklist = &(postdominator_parent->dominator_info.worklist);
		for(int32_t k = 0; k < parent_worklist->current_index; k++){
			/**
			 * Extract our semipostdominated block and use evaluate to perform path compression
			 * and get compute the smallest semidominator number along this path
			 */
			basic_block_t* semipostdominated_block = dynamic_array_get_at(parent_worklist, k);
			basic_block_t* candidate = evaluate(semipostdominated_block);

			/**
			 * If the candidate post evaluation has a smaller semidpostominator number than
			 * the bucket block, we will set the candidate as this block's IPDOM. Otherwise,
			 * we will set this block's IPDOM to be the parent block
			 */
			if(candidate->dominator_info.semidominator_number < semipostdominated_block->dominator_info.semidominator_number){
				semipostdominated_block->dominator_info.immediate_postdominator = candidate;
			} else {
				semipostdominated_block->dominator_info.immediate_postdominator = postdominator_parent;
			}
		}

		//Clear out the bucket now that we've processed
		clear_dynamic_array(parent_worklist);
	}

	/**
	 * Even though we've processed every block, we still need a correction
	 * pass here.
	 *
	 * Lengauer-Tarjan proves:
	 * 	if ipdom(v) != semipostdominator(v):
	 * 		ipdom(v) = ipdom(ipdom(v))
	 *
	 * In other words: "If the candidate is not the semipostdominator, then the true
	 * immediate postdominator is the immediate postdominator of the candidate"
	 */
	for(int32_t i = 1; i < current_reverse_dfs_number; i++){
		//Get the block to work on
		basic_block_t* working_block = reverse_dfs_number_to_vertex_mapping[i];

		//Extract this block's semipostdominator
		basic_block_t* semipostdominator = reverse_dfs_number_to_vertex_mapping[working_block->dominator_info.semidominator_number];

		/**
		 * If the IPDOM is not the semidominator, then the real IPDOM is
		 * the immediate postdominator dominator of said candidate
		 */
		if(working_block->dominator_info.immediate_postdominator != semipostdominator){
			working_block->dominator_info.immediate_postdominator = working_block->dominator_info.immediate_postdominator->dominator_info.immediate_postdominator;
		}
	}

	/**
	 * By definition, the exit block may have no immediate postdominator
	 */
	function_exit_block->dominator_info.immediate_postdominator = NULL;

	//Release the memory now that we're done
	free(reverse_dfs_number_to_vertex_mapping);
}


/**
 * Add a dominated block to the dominator block that we have
 */
static inline void add_dominator_child(basic_block_t* dominator, basic_block_t* dominated){
	//If this is NULL, then we'll allocate it right now
	if(dominator->dominator_children.internal_array == NULL){
		dominator->dominator_children = dynamic_array_alloc();
	}

	//If we do not already have this in the dominator children, then we will add it
	if(dynamic_array_contains(&(dominator->dominator_children), dominated) == NOT_FOUND){
		dynamic_array_add(&(dominator->dominator_children), dominated);
	}
}


/**
 * Build the dominator tree for a given function's blocks
 *
 * For each node in the function, we will use that node's immediate
 * dominator to build a dominator tree
 *
 * Dominator trees are used for SSA form conversion. It is absolutely
 * essential that these be computed upon every run
 *
 * NOTE: DOMINATOR TREES MUST NEVER CONSIDER VIRTUAL EDGES
 */
static inline void build_dominator_trees(dynamic_array_t* function_blocks){
	//For each block in the CFG
	for(int32_t i = function_blocks->current_index - 1; i >= 0; i--){
		//Grab out whatever block we're on
		basic_block_t* current = dynamic_array_get_at(function_blocks, i);

		/**
		 * We will find this block's "immediate dominator". Once we have that,
		 * we will add this block to the "dominator children" set of said immediate
		 * dominator
		 */
		basic_block_t* immediate_dominator = current->dominator_info.immediate_dominator;

		/**
		 * Now we'll go to the immediate dominator's list and add the dominated block in. Of course,
		 * we'll account for the case where there is no immediate dominator. This is possible in
		 * the case of function entry blocks
		 */
		if(immediate_dominator != NULL){
			add_dominator_child(immediate_dominator, current);
		} 
	}
}


/**
 * Add a block to the dominance frontier of the first block
 */
static inline void add_block_to_dominance_frontier(basic_block_t* block, basic_block_t* df_block){
	//If the dominance frontier hasn't been allocated yet, we'll do that here
	if(block->dominance_frontier.internal_array == NULL){
		block->dominance_frontier = dynamic_array_alloc();
	}

	//Let's just check - is this already in there. If it is, we will not add it
	for(int32_t i = 0; i < block->dominance_frontier.current_index; i++){
		//This is not a problem at all, we just won't add it
		if(block->dominance_frontier.internal_array[i] == df_block){
			return;
		}
	}

	//Add this into the dominance frontier
	dynamic_array_add(&(block->dominance_frontier), df_block);
}


/**
 * Calculate the dominance frontiers of every block in the CFG
 *
 * The dominance frontier is every block, in relation to the current block, that:
 * 	Is a successor of a block that IS dominated by the current block
 * 		BUT
 * 	It itself is not dominated by the current block
 *
 * To think of it, it's essentially every block that is "just barely not dominated" by the current block
 *
 * Standard dominance frontier algorithm:
 * 	for all nodes b in the CFG
 * 		if b has less than 2 predecessors
 * 			continue
 * 		else
 * 			for all predecessors p of b
 * 				cursor = p
 * 				while cursor is not IDOM(b)
 * 					add b to cursor DF set
 * 					cursor = IDOM(cursor)
 * 	
 * NOTE: DOMINANCE FRONTIERS MUST NEVER CONSIDER VIRTUAL EDGES
 */
static inline void calculate_dominance_frontiers(dynamic_array_t* function_blocks){
	//Run through every block
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		//Grab this from the array
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);

		//If we have less than 2 successors,the rest of the search here is useless
		if(block->predecessors.current_index < 2){
			continue;
		}

		//Now we run through every predecessor of the block
		for(int32_t j = 0; j < block->predecessors.current_index; j++){
			basic_block_t* cursor = get_edge_at_index(&(block->predecessors), j)->block;

			//While cursor is not the immediate dominator of block
			while(cursor != block->dominator_info.immediate_dominator){
				//Add block to cursor's dominance frontier set
				add_block_to_dominance_frontier(cursor, block);
				
				/**
				 * Cursor now becomes it's own immediate dominator, and
				 * we crawl our way up the CFG
				 */
				cursor = cursor->dominator_info.immediate_dominator;
			}
		}
	}
}


/**
 * A strongly connected component(SCC) is a maximal set of vertices in a directed graph where every
 * vertex could reach every other vertex by following the directed graph
 * 
 * Algorithm StrongConnect(block, stack, SCCS, scc_index):
 * 	block.scc_index = scc_index
 * 	block.lowlink = scc_index
 * 	scc_index += 1
 *
 * 	stack.push(block)
 * 	block.scc_on_stack = true
 *
 *  for each real edge e in v.successors:
 *  	w = e.block
 *
 *  	if w.scc_index == UNDEFINED:
 *  		StrongConnect(w, stack, SCCS, scc_index)
 *
 *  		block.scc_lowlink = min(block.scc_lowlink, w.scc_lowlink)
 *
 *  	else if w.scc_on_stack = true:
 *  		block.scc_lowlink = min(block.scc_lowlink, w.scc_index)
 *
 *  if v.scc_lowlink == v.scc_index:
 *  	SCC = empty set
 *
 * 		repeat:
 * 			w = stack.pop()
 * 			w.scc_on_stack = false;
 * 			SCC.add(w)
 * 		until w == v
 *
 * 		SCCS.append(SCC)
 */
static void strong_connect(basic_block_t* block, heap_stack_t* tarjan_stack, dynamic_array_t* strongly_connected_components, int32_t* scc_index){
	/**
	 * First stamp this block with the current SCC index. Also, as of right now,
	 * the scc_index is the lowest possible known index that we can reach in the
	 * SCC containing this block, so give that the index as well
	 *
	 * The SCC index is another way of DFS numbering, since the recursive flow of this
	 * function is a DFS
	 */
	block->scc_computation_info.index = *scc_index;
	block->scc_computation_info.lowlink = *scc_index;
	(*scc_index)++;

	/**
	 * Push this block onto the stack. This stack will eventually represent our SCC. We push
	 * the block on now because we've reached it, so it must be part of the SCC
	 */
	push(tarjan_stack, block);
	block->scc_computation_info.on_stack = TRUE;

	/**
	 * Now run through all executable(real) successors of this block
	 */
	for(int32_t i = 0; i < block->successors.current_index; i++){
		/**
		 * If it's not a real then skip it, SCCs can only include
		 * real edges
		 */
		cfg_edge_t* successor_edge = get_edge_at_index(&(block->successors), i);
		if(successor_edge->edge_type != EDGE_TYPE_REAL){
			continue;
		}

		basic_block_t* successor = successor_edge->block;

		/**
		 * Case 1: The successor block has never been visited before. This is
		 * known as a "tree edge" because we're at the boundary of the current
		 * SCC. We'll need to recursively explore this successor
		 */
		if(successor->scc_computation_info.index == LT_UNNUMBERED){
			strong_connect(successor, tarjan_stack, strongly_connected_components, scc_index);

			/**
			 * After the recursive exploration, we'll need to update this block's lowlink. The lowlink
			 * of this successor after running strong_connect represents how far back the entire
			 * DFS subtree of the successor can reach. If this is smaller than the current blocks, then
			 * we'll update the current block's to match it
			 */
			if(successor->scc_computation_info.lowlink < block->scc_computation_info.lowlink){
				block->scc_computation_info.lowlink = successor->scc_computation_info.lowlink;
			}

		/**
		 * Case 2: we have an edge to a node that is in the current DFS stack
		 */
		} else if(successor->scc_computation_info.on_stack == TRUE){
			/**
			 * We've found a visited node(on the stack) that this block directly
			 * reaches via an edge. Therefore, if this successor's *INDEX* is smaller
			 * than the current block's *LOWLINK*, we'll set the current block's lowlink to
			 * be the index because it's a point farther back in the DFS tree that we can reach
			 */
			if(successor->scc_computation_info.index < block->scc_computation_info.lowlink){
				block->scc_computation_info.lowlink = successor->scc_computation_info.index;
			}
		}
	}

	/**
	 * If we reach the end of this computation and the block's index is equal to it's
	 * lowlink, it means that this block itself is the farthest point back in the DFS subtree that
	 * we can reach. This means that this block is the *ROOT* of a strongly connected component
	 */
	if(block->scc_computation_info.index == block->scc_computation_info.lowlink){
		/**
		 * We'll need this to be heap allocated due to how we store dynamic arrays
		 */
		dynamic_array_t* strongly_connected_component = dynamic_array_heap_alloc();

		/**
		 * Keep popping values off of the tarjan stack until find
		 * the original block. These members on the stack represent our
		 * strongly connected component
		 */
		basic_block_t* member;
		do {
			member = pop(tarjan_stack);
			member->scc_computation_info.on_stack = FALSE;
			dynamic_array_add(strongly_connected_component, member);
		} while(member != block);

		/**
		 * Finally add this to our list of all strongly connected components
		 */
		dynamic_array_add(strongly_connected_components, strongly_connected_component);
	}
}


/**
 * Add all cyclic blocks from the given strongly connected component into our
 * set of all cyclic blocks. Remember that an SCC is considered cyclic if 
 * either is true:
 * 	1.) The SCC contains more than one block. By definition, since all blocks in an SCC
 * 		must be reachable from eachother this must form a cycle.
 * 			Example: SCC {a c}
 * 						a -> c
 * 						c -> a
 * 			Therefore we have a cycle
 * 	2.) The SCC contains exactly one block that contains a self-edge. This is pretty
 * 		self explanatory
 */
static inline void add_cyclic_blocks_from_scc(dynamic_array_t* scc, dynamic_array_t* cyclic_blocks){
	/**
	 * Case 1: we have an SCC with more than one block in it. By definition this
	 * is a cyclic SCC and we must add all blocks into the set of cyclic blocks
	 */
	if(scc->current_index > 1){
		for(int32_t i = 0; i < scc->current_index; i++){
			dynamic_array_add(cyclic_blocks, dynamic_array_get_at(scc, i));
		}

	/**
	 * Case 2: we have a so-called singleton SCC. This is cyclicaly *ONLY* if
	 * the single block contains a *REAL* edge back to itself
	 */
	} else {
		basic_block_t* single_block = dynamic_array_get_from_back(scc);

		/**
		 * Run through all of our single block's successors trying to find a
		 * self-edge
		 */
		u_int8_t has_self_edge = FALSE;
		for(int32_t i = 0; i < single_block->successors.current_index; i++){
			cfg_edge_t* edge = get_edge_at_index(&(single_block->successors), i);
			
			/**
			 * Analysis edges are irrelevant to us in this scenario
			 */
			if(edge->edge_type != EDGE_TYPE_REAL){
				continue;
			}

			/**
			 * If we find this, that means that we do have a self edge. We can
			 * set the flag and there's no point in further exploration
			 */
			if(edge->block == single_block){
				has_self_edge = TRUE;
				break;
			}
		}

		/**
		 * If we did find a self-edge then this is a cyclic block
		 */
		if(has_self_edge == TRUE){
			dynamic_array_add(cyclic_blocks, single_block);
		}
	}
}


/**
 * Since Ollie considers infinite looping as valid behavior that needs to be preserved just the same
 * as regular function returns, we will need to go through and emit virtual edges from every cyclical
 * block that may be infinite to the virtual function exit block. This is done using the Tarjan Strongly
 * Connected Component algorithm to first identify SCCs, then identifying which SCCs are cyclical and
 * adding their blocks to a list of cyclic blocks, and finally emitting virtual edges from each cyclic
 * block to the exit block
 *
 * NOTE: obviously due to the halting problem it's not possible to positively identify
 * infinite execution all of the time. This algorithm just guess as to what *could* be infinite
 *
 * NOTE: by the time we get here, the function_blocks set should already contain exclusively reachable blocks
 */
static inline void insert_virtual_edges_for_potentially_infinite_execution(dynamic_array_t* function_blocks, basic_block_t* function_exit){
	/**
	 * Initialize a heap stack and a dynamic array of strongly connected components. Each strongly
	 * connected component is itself a dynamic array so this is a dynamic array of dynamic arrays.
	 * We will also compile a list of cyclic blocks that we'll populate later on in the process
	 */
	heap_stack_t stack = heap_stack_alloc();
	dynamic_array_t strongly_connected_components = dynamic_array_alloc_initial_size(function_blocks->current_index);
	dynamic_array_t cyclic_blocks = dynamic_array_alloc();

	/**
	 * Step 1: Initialize Tarjan's SCC algorithm
	 * For each function block, we need to initialize the following:
	 * 	1.) Set the index to be unnumbered. The index represents the order in which the
	 * 	  	DFS visits this node
	 * 	2.) Set the lowlink to be unnumbered. The lowlink represents the earliest indexed
	 * 		node that can still be reached while maintaining the current SCC search
	 * 	3.) Flag that we're not on the stack
	 */
	int32_t tarjan_index = 0;
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);
		block->scc_computation_info.index = LT_UNNUMBERED;
		block->scc_computation_info.lowlink = LT_UNNUMBERED;
		block->scc_computation_info.on_stack = FALSE;
	}

	/**
	 * Step 2: For each function block, we'll now compute the strongly connected component that contains
	 * this given block. We'll only do this if the block's SCC index has a value of "Unnumbered", 
	 * meaning that it is not yet part of a strongly connected component
	 */
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);
		if(block->scc_computation_info.index == LT_UNNUMBERED){
			strong_connect(block, &stack, &strongly_connected_components, &tarjan_index);
		}
	}

	/**
	 * Step 3: For each strongly connected component, we will detect which cyclic blocks
	 * exist and compile a list of them. An SCC is considered to be cyclic if:
	 * 	1.) It has more than one block. This is because all blocks in an SCC can reach
	 * 		all other blocks in the same SCC. For this to be true, there must be a cycle
	 * 	2.) It has exactly one block with a self-edge. This is self explanatory
	 */
	for(int32_t i = 0; i < strongly_connected_components.current_index; i++){
		add_cyclic_blocks_from_scc(dynamic_array_get_at(&strongly_connected_components, i), &cyclic_blocks);
	}

	/**
	 * Step 4: now that we have a set of all cyclic blocks, for each cyclic block, we'll emit
	 * a virtual(analysis only) edge from said block to the virtual exit block(function exit block)
	 * This virtual edge symbolically represents potential nontermination as a valid path to the exit,
	 * which is how Ollie will preserve nontermination behavior as important
	 */
	for(int32_t i = 0; i < cyclic_blocks.current_index; i++){
		basic_block_t* cyclic_block = dynamic_array_get_at(&cyclic_blocks, i);
		add_successor(cyclic_block, function_exit, EDGE_TYPE_VIRTUAL);
	}

	/**
	 * Cleanup: we'll deallocate all of the SCC sets, the overall SCC list, and the heap
	 * stack that we used
	 */
	for(int32_t i = 0; i < strongly_connected_components.current_index; i++){
		dynamic_array_t* scc_array = dynamic_array_get_at(&strongly_connected_components, i);
		dynamic_array_heap_dealloc(&scc_array);
	}

	dynamic_array_dealloc(&cyclic_blocks);
	dynamic_array_dealloc(&strongly_connected_components);
	heap_stack_dealloc(&stack);
}


/**
 * Add a block to the reverse dominance frontier of the first block
 */
static inline void add_block_to_reverse_dominance_frontier(basic_block_t* block, basic_block_t* rdf_block){
	//If the dominance frontier hasn't been allocated yet, we'll do that here
	if(block->reverse_dominance_frontier.internal_array == NULL){
		block->reverse_dominance_frontier = dynamic_array_alloc();
	}

	//Let's just check - is this already in there. If it is, we will not add it
	for(int32_t i = 0; i < block->reverse_dominance_frontier.current_index; i++){
		if(block->reverse_dominance_frontier.internal_array[i] == rdf_block){
			return;
		}
	}

	//Add this into the dominance frontier
	dynamic_array_add(&(block->reverse_dominance_frontier), rdf_block);
}


/**
 * Calculate the reverse dominance frontiers of every block in the CFG
 *
 * The reverse dominance frontier is every block, in relation to the current block, that:
 * 	Is a predecessor of a block that IS postdominated by the current block
 * 		BUT
 * 	It itself is not postdominated by the current block
 *
 * To think of it, it's essentially every block that is "just barely not postdominated" by the current block
 *
 * Standard reverse dominance frontier algorithm:
 * 	for all nodes b in the CFG
 * 		if b has less than 2 successors 
 * 			continue
 * 		else
 * 			for all successors p of b
 * 				cursor = p
 * 				while cursor is not IPDOM(b)
 * 					add b to cursor RDF set
 * 					cursor = IPDOM(cursor)
 * 	
 */
static inline void calculate_reverse_dominance_frontiers(dynamic_array_t* function_blocks){
	//Run through every block
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		//Grab this from the array
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);

		//If we have less than 2 successors,the rest of the search here is useless
		if(block->successors.current_index < 2){
			continue;
		}

		//Now we run through every successor of the block
		for(int32_t j  = 0; j  < block->successors.current_index; j++){
			//Extract the successor
			basic_block_t* cursor = get_edge_at_index(&(block->successors), j)->block;

			//While cursor is not the immediate postdominator of block
			while(cursor != block->dominator_info.immediate_postdominator){
				//Add block to cursor's reverse dominance frontier set
				add_block_to_reverse_dominance_frontier(cursor, block);
				
				/**
				 * Cursor now becomes it's own immediate postdominator, and
				 * we crawl our way down the CFG
				 */
				cursor = cursor->dominator_info.immediate_postdominator;
			}
		}
	}
}


/**
 * Remove any edges in the predecessor or successor sets that are marked as "virtual". These
 * edges are only useful for analysis and they do *NOT* represent real edges. As such, after
 * the analysis is done we'll delete them
 */
static inline void remove_all_virtual_successor_and_predecessors(dynamic_array_t* function_blocks){
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);

		/**
		 * If and only if we have virtual predecessors, invoke the helper
		 * to go through and remove them all
		 */
		if(block->predecessors.virtual_edge_count > 0){
			remove_all_analysis_edges(&(block->predecessors));
		}

		/**
		 * If and only if we have virtual successors, invoke the helper
		 * to go through and remove them all
		 */
		if(block->successors.virtual_edge_count > 0){
			remove_all_analysis_edges(&(block->successors));
		}
	}
}


/**
 * A recursive post order simplifies the code, so it's what we'll use here
 */
static void post_order_traversal_rec(dynamic_array_t* post_order_traversal, basic_block_t* entry){
	//If we've visited this one before, skip
	if(entry->visited == TRUE){
		return;
	}

	//Otherwise mark that we've visited
	entry->visited = TRUE;

	//Run through every successor
	for(int32_t i = 0; i < entry->successors.current_index; i++){
		//Recursive call to every child first
		post_order_traversal_rec(post_order_traversal, get_edge_at_index(&(entry->successors), i)->block);
	}
	
	//Now we'll finally visit the node
	dynamic_array_add(post_order_traversal, entry);
}


/**
 * Special exposes post order traversal API. The postorder traversal is needed
 * specifically in branch reduction in the optimizer/postprocessor. In this case,
 * we'll need a pre-allocated dynamic array to be passed in
 */
void get_post_order_traversal(dynamic_array_t* function_blocks, basic_block_t* function_entry_block, dynamic_array_t* post_order_traversal){
	//Reset the visited status
	reset_visit_status_for_function(function_blocks);

	//Seed the recursive helper with the entry block and let it do the rest
	post_order_traversal_rec(post_order_traversal, function_entry_block);
}


/**
 * Does the candidate block postdominate the given block? This means that, in order to go from
 * the given block to the function's exit, all paths must flow through the candidate block
 */
u_int8_t does_block_postdominate_given(basic_block_t* candidate, basic_block_t* given){
	/**
	 * So long as we have postdominators to check we will keep checking
	 */
	basic_block_t* postdominator_cursor = given;
	while(postdominator_cursor != NULL){
		/**
		 * If the candidate is equal to the cursor block, then we have
		 * a match and the candidate does postdominate the given block
		 */
		if(candidate == postdominator_cursor){
			return TRUE;
		}

		/**
		 * Otherwise we need to go one level up the postdominator chain
		 * and consider the current cursor's immediate postdominator
		 */
		postdominator_cursor = postdominator_cursor->dominator_info.immediate_postdominator;
	}

	/**
	 * If we made it here then the given block does not postdominate the candidate
	 */
	return FALSE;
}


/**
 * Does the candidate block dominate the given block? This means that, in order to go from the
 * function entry to the given block, all paths must flow throw the candidate block
 */
u_int8_t does_block_dominate_given(basic_block_t* candidate, basic_block_t* given){
	/**
	 * So long as we have dominators to check we will keep checking
	 */
	basic_block_t* dominator_cursor = given;
	while(dominator_cursor != NULL){
		/**
		 * If the candidate is equal to the cursor block, then we have
		 * a match and the candidate does dominate the given block
		 */
		if(candidate == dominator_cursor){
			return TRUE;
		}

		/**
		 * Otherwise we need to go one level up the dominator chain
		 * and consider the current cursor's immediate dominator
		 */
		dominator_cursor = dominator_cursor->dominator_info.immediate_postdominator;
	}

	/**
	 * If we made it here then the given block does not dominate the candidate
	 */
	return FALSE;
}


/**
 * We'll go through in the regular traversal, pushing each node onto the stack in
 * postorder. 
 */
static void reverse_post_order_traversal_reverse_cfg_rec(heap_stack_t* stack, basic_block_t* block){
	//If we've already seen this then we're done
	if(block->visited == TRUE){
		return;
	}

	//Mark it as visited
	block->visited = TRUE;

	//For every child(predecessor-it's reverse), we visit it as well
	for(int32_t i = 0; i < block->predecessors.current_index; i++){
		reverse_post_order_traversal_reverse_cfg_rec(stack, get_edge_at_index(&(block->predecessors), i)->block);
	}

	//Now we can push entry onto the stack
	push(stack, block);
}


/**
 * Get the reverse post order traversal over the reverse CFG(successors are predecessors and vice versa). This on-demand traversal
 * grabber requires a pre-allocated array to be passed in that will store the traversal
 */
void get_reverse_post_order_reverse_cfg_traversal(dynamic_array_t* function_blocks, basic_block_t* function_exit_block, dynamic_array_t* reverse_post_order_traversal){
	//Relies on a stack for traversal
	heap_stack_t stack = heap_stack_alloc();

	//Wipe the status for all of these blocks
	reset_visit_status_for_function(function_blocks);

	//Seed the recursive traversal with the exit block and let it run
	reverse_post_order_traversal_reverse_cfg_rec(&stack, function_exit_block);

	/**
	 * Offload the entire stack in order to give us the full reverse
	 * traversal that we're after
	 */
	while(heap_stack_is_empty(&stack) == FALSE){
		dynamic_array_add(reverse_post_order_traversal, pop(&stack));
	}
	
	//Free this up when we're done
	heap_stack_dealloc(&stack);
}


/**
 * Get the nearest marked postdominator of a given block
 *
 * The algorithm here is simple: Since we already have all immediate
 * postdominators calculated, we inherently have a postdominator tree
 * that we can leverage and walk. 
 *
 * 			D
 * 			|	
 * 			C(mark)
 *			|
 * 			B
 * 			|
 * 			A
 *
 * If we are searching for A's nearest marked postdominator, we'll maintain
 * a cursor, walk up the tree by going from cursor to IPDOM(cursor), and 
 * bailing out whenever we have a marked value
 *
 * Algorithm Nearest Marked Postdominator(Block b):
 * 		cursor = IPDOM(b)
 * 		
 * 		while cursor != NULL:
 * 			if cursor is marked:
 * 				return cursor
 *
 * 			cursor = IPDOM(cursor)
 *
 * 		return NULL
 *
 *
 * NOTE: in order for this to be accurate, we must have already computed
 * the immediate postdominators of all blocks within the function that this
 * block comes from
 */
basic_block_t* get_nearest_marked_postdominator(basic_block_t* block){
	//We seed the search with the first(closest) dominator that we have
	basic_block_t* cursor = block->dominator_info.immediate_postdominator;

	while(cursor != NULL){
		//This block contains a mark, so we give it back
		if(cursor->contains_mark == TRUE){
			return cursor;
		}

		//Otherwise, climb the tree by going up to this one's IPDOM
		cursor = cursor->dominator_info.immediate_postdominator;
	}

	/**
	 * If we get here, then the cursor went to NULL. In this case, there
	 * is no nearest *marked* postdominator
	 */
	return NULL;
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
 * Replace the given replacement area if said area matches the target
 *
 * This function returns TRUE if a replacement occurred, false if now
 */
static inline u_int8_t replace_target_variable_if_match(three_addr_var_t** replacement_area, three_addr_var_t* target, three_addr_var_t* replacement){
	/**
	 * If the replacement area does not match the target then do not replace
	 */
	if(variables_equal(*replacement_area, target) == FALSE){
		return FALSE;
	}

	/**
	 * Otherwise overwrite the replacement area with a distinct copy of the replacement
	 */
	*replacement_area = emit_var_copy(replacement);
	return TRUE;
}


/**
 * Recursively crawl an initializer and replace all of the references to target
 * in the initializer with the replacement. This has to be recursive because
 * initializers can be defined recursively
 */
static void replace_all_variable_references_in_initializer(three_addr_initializer_t* initializer, three_addr_var_t* target, three_addr_var_t* replacement){
	/**
	 * We may call this blindly in our generic case so just leave if this is NULL
	 */
	if(initializer == NULL){
		return;
	}

	/**
	 * Spin through all values in the given initializer. We only care about variables
	 * and sub-initializers for our purposes here 
	 */
	for(int32_t i = 0; i < initializer->results.results_current_index; i++){
		initializer_result_t* result = get_intializer_result_at_index(initializer, i);
		switch(result->result_type){
			case INITIALIZER_RESULT_TYPE_CONSTANT: {
				break;
			}

			case INITIALIZER_RESULT_TYPE_VARIABLE: {
				replace_target_variable_if_match(&(result->value.variable_value), target, replacement);
				break;
			}

			case INITIALIZER_RESULT_TYPE_SUB_INITIALIZER: {
				replace_all_variable_references_in_initializer(result->value.initializer_value, target, replacement);
				break;
			} 
		}
	}
}


/**
 * Run through and replace all of the variables that match the target with copies of the given replacement
 */
static inline void replace_all_variable_references_in_parameter_array(dynamic_array_t* parameters, three_addr_var_t* target, three_addr_var_t* replacement){
	for(int32_t i = 0; i < parameters->current_index; i++){
		replace_target_variable_if_match((three_addr_var_t**)&(parameters->internal_array[i]), target, replacement);
	}
}


/**
 * Replace all usages of the target variable with copies of the replacement inside of the given
 * parameter results array
 */
static inline void replace_all_variable_references_in_parameter_results(parameter_results_array_t* parameter_results, three_addr_var_t* target, three_addr_var_t* replacement){
	/**
	 * Spin through all entries in the parameter result array
	 */
	for(int32_t i = 0; i < parameter_results->current_index; i++){
		parameter_result_t* result = get_result_at_index(parameter_results, i);
		switch(result->result_type){
			/**
			 * Constants are of no concern for this specific value
			 */
			case PARAM_RESULT_TYPE_CONST: {
				break;
			}

			/**
			 * For initailizers we can invoke the independent
			 * helper to take care of it
			 */
			case PARAM_RESULT_TYPE_INITIALIZER: {
				replace_all_variable_references_in_initializer(result->param_result.initializer_result, target, replacement);
				break;
			}

			/**
			 * And for variables just use the helper
			 */
			case PARAM_RESULT_TYPE_VAR: {
				replace_target_variable_if_match(&(result->param_result.variable_result), target, replacement);
				break;
			}
		}
	}
}


/**
 * Replace all references of the target variable with the given replacement inside of a phi
 * parameter array
 *
 * This function returns TRUE if a change occurred and false if not
 */
static inline u_int8_t replace_all_variable_references_in_phi_parameters(phi_parameter_array_t* parameters, three_addr_var_t* target, three_addr_var_t* replacement) {
	u_int8_t changed = FALSE;

	for(int32_t i = 0; i < parameters->current_index; i++){
		phi_parameter_t* parameter = get_phi_parameter_at_index(parameters, i);
		changed |= replace_target_variable_if_match(&(parameter->variable), target, replacement);
	}

	return changed;
}


/**
 * Recursively traverse this block and all of it's successors to replace all possible uses of the
 * given "target" variable with the given replacement. In the event that we perform replacement
 * inside of a phi function and that phi function becomes redundant, we will add said phi function
 * to the worklist so that it can be removed accordingly
 *
 * TOOD NEED SYSTEM CALL SUPPORT
 */
static void replace_all_variable_uses_with_given(basic_block_t* block, three_addr_var_t* target, three_addr_var_t* replacement, dynamic_array_t* worklist){
	/**
	 * Flag that we've been to this block
	 */
	block->visited = TRUE;

	/**
	 * Spin through all instructions in this given block. Some
	 * instructions require special handling
	 */
	instruction_t* cursor = block->leader_statement;
	while(cursor != NULL){
		switch(cursor->statement_type){
			case THREE_ADDR_CODE_FUNC_CALL: {
				if(cursor->call_storage.has_been_lowered == FALSE){
					replace_all_variable_references_in_parameter_results(&(cursor->call_storage.parameter_results), target, replacement);
				} else {
					replace_all_variable_references_in_parameter_array(&(cursor->parameters.function_call_parameters), target, replacement);
				}

				break;
			}

			case THREE_ADDR_CODE_INDIRECT_FUNC_CALL: {
				replace_target_variable_if_match(&(cursor->operands.oir.operand1), target, replacement);

				if(cursor->call_storage.has_been_lowered == FALSE){
					replace_all_variable_references_in_parameter_results(&(cursor->call_storage.parameter_results), target, replacement);
				} else {
					replace_all_variable_references_in_parameter_array(&(cursor->parameters.function_call_parameters), target, replacement);
				}

				break;
			}

			/**
			 * Phis are a special case. We will do our replacement, and then if we determine
			 * that this phi has been made redundant by said replacement, we'll add it to
			 * the worklist
			 */
			case THREE_ADDR_CODE_PHI_STMT:{
				u_int8_t replacement_occurred = replace_all_variable_references_in_phi_parameters(&(cursor->parameters.phi_parameters), target, replacement);

				/**
				 * *IF* we did do a replacement *AND* the phi is now trivial, then we can add it to
				 * the worklist. We don't want to blindly add trivial phi's as there may be a bunch on the
				 * worklist already
				 */
				if(replacement_occurred == TRUE && find_trivial_phi_replacement(cursor) != NULL){
					dynamic_array_add(worklist, cursor);
				}

				break;
			}

			/**
			 * By default we're just going to try and replace every
			 * single eligible variable that could possibly exist
			 */
			default: {
				replace_all_variable_references_in_initializer(cursor->operands.oir.initializer_operand, target, replacement);
				replace_target_variable_if_match(&(cursor->operands.oir.operand1), target, replacement);
				replace_target_variable_if_match(&(cursor->operands.oir.operand2), target, replacement);
				replace_target_variable_if_match(&(cursor->operands.oir.destination_address_expression.address_operand1), target, replacement);
				replace_target_variable_if_match(&(cursor->operands.oir.destination_address_expression.address_operand2), target, replacement);
				replace_target_variable_if_match(&(cursor->operands.oir.source_address_expression.address_operand1), target, replacement);
				replace_target_variable_if_match(&(cursor->operands.oir.source_address_expression.address_operand2), target, replacement);
				break;
		 	}
		}

		cursor = cursor->next_statement;
	}

	/**
	 * Spin through all of the successors and visit the ones that we
	 * haven't been to already
	 */
	for(int32_t i = 0; i < block->successors.current_index; i++){
		/**
		 * Get the successor out. If it was already visited then we can
		 * move along
		 */
		cfg_edge_t* successor = get_edge_at_index(&(block->successors), i);
		if(successor->block->visited == TRUE){
			continue;
		}

		/**
		 * Recursively visit the successor and all of it's successor to get a full
		 * replacement in the CFG
		 */
		replace_all_variable_uses_with_given(successor->block, target, replacement, worklist);
	}
}


/**
 * Crawl all of the function blocks and remove any/all phi functions that
 * are determined to be trivial. This removal usually looks like replacing
 * said phi with a regular copy assignment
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
 * If a phi function is determined to be trival, all uses of its assignee
 * can be replaced with the single distinct remaining phi operand, and the
 * phi function can be removed entirely
 *
 * This will be done using a worklist algorithm because phi reductions can have
 * a cascading effect, where making one phi redundant can make others that
 * use that phi's result redundant as well
 */
void remove_all_trivial_phi_functions(dynamic_array_t* function_blocks){
	/**
	 * A simple dynamic array will do for the worklist
	 */
	dynamic_array_t phi_worklist = dynamic_array_alloc();

	/**
	 * Initial worklist population using a crawl of all function
	 * blocks. We will add phi functions that we consider to be trivial. This
	 * step does not include any actual phi conversions
	 */
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		basic_block_t* current_block = dynamic_array_get_at(function_blocks, i);

		instruction_t* phi_cursor = current_block->leader_statement;
		while(phi_cursor != NULL && phi_cursor->statement_type == THREE_ADDR_CODE_PHI_STMT){
			/**
			 * If the helper returns a non-NULL value, then this phi is trivial. We
			 * will add it to the worklist accordingly
			 */
			three_addr_var_t* trivial_phi_replacement = find_trivial_phi_replacement(phi_cursor);
			if(trivial_phi_replacement != NULL){
				dynamic_array_add(&phi_worklist, phi_cursor);
			}

			phi_cursor = phi_cursor->next_statement;
		}
	}

	/**
	 * Now that we have the initial worklist populated, we will 
	 * run through and keep removing things from the worklist
	 */
	while(dynamic_array_is_empty(&phi_worklist) == FALSE){
		/**
		 * Get the value from the back of the worklist and recompute
		 * this value's trivial phi replacement
		 */
		instruction_t* trivial_phi = dynamic_array_delete_from_back(&phi_worklist);
		basic_block_t* trivial_phi_block = trivial_phi->block_contained_in;
		three_addr_var_t* trivial_phi_replacement = find_trivial_phi_replacement(trivial_phi);

		/**
		 * This trivial phi is now entirely useless so we can delete it to avoid
		 * confusion in the next step
		 */
		delete_statement(trivial_phi);

		/**
		 * Now that we have the replacement in hand, we are going to replace all uses
		 * of the phi's assignee with the given value. We'll need to reset the visited
		 * status for this to work properly. This helper function will populate the worklist
		 * if it's reduction is able to find more redundant phi's that we need to take a
		 * look at
		 */
		reset_visit_status_for_function(function_blocks);
		replace_all_variable_uses_with_given(trivial_phi_block,
												trivial_phi->operands.oir.assignee,
												trivial_phi_replacement,
												&phi_worklist);
	}

	/**
	 * Worklist teardown once complete
	 */
	dynamic_array_dealloc(&phi_worklist);
}


/**
 * We will calculate:
 *  1.) Immediate dominators using Lengauer-Tarjan
 *  2.) Dominator Trees
 *  3.) Dominance Frontiers
 *  4.) Identify potential infinitie execution with Tarjan SCCs
 *  5.) Add analysis only edges on infinite SCCs
 *  6.) Immediate Postdominators with analysis edges
 *  7.) Reverse Dominance frontiers with analysis edgse
 *  8.) Remove all virtual edges
 *
 * For every block in the given function. This externally facing API hides all of
 * the complexity behind it
 *
 * NOTE: this function expects to be operating on a set of function blocks that has had unreachable blocks eliminated
 */
void calculate_all_control_flow_relations_for_function(basic_block_t* function_entry_block, basic_block_t* function_exit_block, dynamic_array_t* function_blocks){
	/**
	 * Before going forward, we must know the immediate dominator for every
	 * single block. We use the efficient Lengauer-Tarjan algorithm to 
	 * do this for all function blocks in one go
	 *
	 * Immediate dominators are a prerequisite for two other essential
	 * graph relations: dominator trees and dominance frontiers. These
	 * *must* be computed upon every run
	 *
	 * NOTE: IMMEDIATE DOMINATORS MUST NEVER CONSIDER VIRTUAL EDGES
	 */
	compute_immediate_dominators(function_entry_block, function_blocks);

	/**
	 * Now that we have the immediate dominators needed, we can create
	 * our dominator tree for this function.
	 *
	 * Dominator trees are used for SSA form conversion. It is absolutely
	 * essential that these be computed upon every run
	 *
	 * NOTE: DOMINATOR TREES MUST NEVER CONSIDER VIRTUAL EDGES
	 */
	build_dominator_trees(function_blocks);

	/**
	 * Dominance frontiers are essential for inserting phi functions when performing
	 * an SSA conversion. It is for this reason that we must calculate them upon every 
	 * run of the control flow calculator
	 *
	 * NOTE: DOMINANCE FRONTIERS MUST NEVER CONSIDER VIRTUAL EDGES
	 */
	calculate_dominance_frontiers(function_blocks);

	/**
	 * Ollie considers all potentially infinite loops as valid "end case" behavior. In other words,
	 * a function looping infinitely and never returning is considered to be behavior that we need
	 * to preserve. In order to preserve this behavior, we will need to emit a virtual edge to every
	 * potentially infinitely looping block to the virtual exit block(our function exit block that all
	 * functions have). There is a whole process for doing this that involves finding the cyclic SCCs
	 * in our CFG and adding virtual edges to their members which is detailed in this function
	 *
	 * Importantly, we only want virtual edges to exist for the IPDOM and RDF computations. Once these
	 * computations are complete, all virtual edges are removed. This means that virtual edges exist only
	 * in the graph analyzer and nowhere else
	 */
	insert_virtual_edges_for_potentially_infinite_execution(function_blocks, function_exit_block);

	/**
	 * Immediate postdominators are also computed with the Lengauer-Tarjan linear
	 * time algorithm, just on the reversed CFG *WITH ANALYSIS EDGES*. The IPDOMS are needed
	 * to find the reverse dominance frontier, and they're also used when we perform branch 
	 * reduction in the optimizer(see nearest_marked_postdominator). The immediate postdominators
	 * make use of analysis only edges as well as real edges because we need to model that 
	 * potential nontermination is a valid potential exit scenario
	 */
	compute_immediate_postdominators(function_exit_block, function_blocks);

	/**
	 * Reverse dominance frontiers are the same as regular dominance frontiers(just
	 * barely not *post*dominated by a block X) and are used when we are doing
	 * mark and sweep. The reverse dominance frontier is thus calculated every
	 * time we do this. The reverse dominance frontiers also consider virtual edges, because
	 * we need to model potential nontermination as a valid "end case" for a CFG The algorithm 
	 * relies on immediate postdominators, which is why this comes last
	 */
	calculate_reverse_dominance_frontiers(function_blocks);

	/**
	 * Now that we've done all of our analysis, we can completely remove all
	 * of the analysis edges that we've inserted for loop detection. Doing this
	 * now allows us to avoid confusion elsewhere when we're iterating over
	 * edge sets
	 */
	remove_all_virtual_successor_and_predecessors(function_blocks);
}


/**
 * Destroy all old control relations in anticipation of new ones coming in. This 
 * operates on a per-function level
 *
 * It is *very* important that we clean these all up. Otherwise, we may be left
 * over with artifacts from previous runs that skew our results
 */
void cleanup_all_control_relations(dynamic_array_t* function_blocks){
	for(int32_t i = 0; i < function_blocks->current_index; i++){
		//Grab the block out
		basic_block_t* block = dynamic_array_get_at(function_blocks, i);

		//Wipe the immediate dominator slate clean
		initialize_block_for_idom_computation(block);

		if(block->dominance_frontier.internal_array != NULL){
			dynamic_array_dealloc(&(block->dominance_frontier));
		}

		if(block->reverse_dominance_frontier.internal_array != NULL){
			dynamic_array_dealloc(&(block->reverse_dominance_frontier));
		}

		if(block->dominator_children.internal_array != NULL){
			dynamic_array_dealloc(&(block->dominator_children));
		}
	}
}
