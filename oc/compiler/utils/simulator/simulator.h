/**
 * Author: Jack Robbins
 * This header file defines the APIs used for the OIR simulator. The OIR simulator allows us
 * to simulate the execution of chains of instructoins. This is particularly useful when it comes
 * to branch reduction when we're able to simplify branching statements
 */

#ifndef OIR_SIMULATOR_H
#define OIR_SIMULATOR_H

#include "../x86_cpu_flags.h"
#include "../basic_block/basic_block.h"
#include <sys/types.h>

/**
 * Simple enum for distinguishing between types
 */
typedef enum {
	RESULT_TYPE_NONE,
	RESULT_TYPE_CONST,
	RESULT_TYPE_VAR,
} simulated_execution_result_type_t;


/**
 * A simluated execution returns the flag register after execution
 * and a boolean denoting whether a simulation was even possible. If
 * the simulation was not possible, the flags register is junk
 */
typedef struct simulated_flags_t simulated_flags_t;
struct simulated_flags_t{
	RFLAGS_t flag_register;
	int32_t simulated_value;
	u_int8_t simulation_possible;
};

/**
 * For simulating conditional moves we won't be returning a block but rather
 * a constant or variable result
 */
typedef struct simulated_execution_result_t simulated_execution_result_t;
struct simulated_execution_result_t {
	union {
		three_addr_var_t* variable_value;
		three_addr_const_t* constant_value;
	} value;

	simulated_execution_result_type_t result_type;
};

#define BLANK_SIMULATED_FLAGS (simulated_flags_t){{0}, 0, FALSE}
#define BLANK_SIMULATED_EXECUTION_RESULT (simulated_execution_result_t){{NULL}, RESULT_TYPE_NONE}

/**
 * Simulate the execution of the given instruction. The simulation will not return the actual value result, instead
 * we will return a struct that contains a boolean noting whether we even could simulate this, and a flag register
 * that represents the state of RFLAGS after this instruction executes
 *
 * There is no guarantee that an instruction passed into this simulator can be simulated
 */
simulated_flags_t simulate_instruction_flags_after_execution(instruction_t* instruction);

/**
 * Simulate the value of an offset-adjusted input using the given variable and the given offset. This is intended
 * to be used for the subtraction statements that preceed indirect jumps. In the event that a constant assignment to
 * the given variable cannot be found in the block, then this simulation is not possible. There is no guarantee that
 * any set of values passed into the simulator can be simulated
 */
simulated_flags_t simulate_value_after_offset_adjustment(basic_block_t* basic_block, three_addr_var_t* variable, int32_t offset);

/**
 * Simulate the execution of an indirect jump statement given the integer value of the input. In the event that the
 * integer value does not exist within the jump statement, we will panic. This would mean that the jump statement
 * can never execute properly. This will return the block that will always be jumped to, given the value
 */
basic_block_t* simulate_indirect_jump_execution(instruction_t* indirect_jump_statement, int32_t value);

/**
 * Given the flags at the time of branch execution, determine which branch in the given branch
 * statement we'd jump to. This will always return a valid block, because a branch must always execute
 * in a way that gives one block back
 */
basic_block_t* simulate_branch_execution_given_flags(instruction_t* branch_statement, u_int8_t comes_from_fp_comparison, RFLAGS_t flags);

/**
 * Given the flags at the time of conditional move execution, determine what value the given conditional move will always select. This
 * will always return a valid variable or constant, because the conditional move must always execute in a way that gives back one value
 */
simulated_execution_result_t simulate_conditional_move_given_flags(instruction_t* conditional_move_statement, u_int8_t comes_from_fp_comparison, RFLAGS_t flags);

#endif /* OIR_SIMULATOR_H */
