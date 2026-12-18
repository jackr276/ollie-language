/**
 * Author: Jack Robbins
 * This file contains the definitions for all of the constants used
 * by the ollie compiler
*/

//Include guards
#ifndef OLLIE_COMPILER_CONSTANTS_H
#define OLLIE_COMPILER_CONSTANTS_H

#define TRUE 1
#define FALSE 0

//Can also have success/failure too
#define SUCCESS 1
#define FAILURE 0

//We need handlers for the no_error and generic error case
#define NO_ERROR 0
#define GENERIC_ERROR 1

//For loops, we estimate that they'll execute 10 times each
#define LOOP_ESTIMATED_COST 10

//Flags that a variable has never had its ID set
#define NEVER_SET -1

/**
 * The maximum average distance between consecutive case values for 
 * a switch statement to be considered as internally jump table eligible
 */
#define MAX_AVERAGE_CASE_DIFFERENCE 30

/**
 * The minimum number of case statements that we must have to be considered
 * for a switch statement at all
 */
#define MIN_CASE_MEMBERS 2

/**
 * The minimum number of members required for an in statement to be converted into
 * a switch statement. Anything below this number will be taken for conditional move
 * or if else if conversion
 */
#define MIN_IN_SWITCH_MEMBERS 4

/**
 * The maximum member count that we can have for a conditional move chain for
 * an in statement
 */
#define MAX_IN_CONDITIONAL_MOVE_MEMBERS 6

/**
 * The maximum number of conditionals for an if to conditional move chain
 * optimization. This is limited because conditional moves in excess
 * can create massive live ranges and lead to spilling
 */
#define MAX_IF_TO_CMOV_CONDITIONALS 4

//All error sizes are 2000
#define ERROR_SIZE 2000

//Default initializer list is of size 8
#define DEFAULT_INITIALIZER_LIST_SIZE 8

/**
 * The maximum number of register passed parameters - this differs
 * for each class of register. General purpose has 6, SSE has 8
 */
#define MAX_GP_REGISTER_PASSED_PARAMS 6
#define MAX_SSE_REGISTER_PASSED_PARAMS 8

//The size that it takes for a parameter to be callee-saved
#define CALLEE_SAVED_REGISTER_STACK_SIZE_BYTES 8

//The number of colors that we have for general use registers
#define K_COLORS_GEN_USE 15

//The number of colors that we have for XMM floating point registers
#define K_COLORS_SSE 16

//A load and a store generate 2 instructions when we load
//from the stack
#define LOAD_COST 2

//Storing also generates 2 instructions
#define STORE_COST 2

//A large prime for hashing
#define LARGE_PRIME 611593

//Default size for a token array is 8. This is smaller because we don't likely
//have tons of tokens in our macro
#define TOKEN_ARRAY_DEFAULT_SIZE 8 

//The default is 16 -- this can always be reupped
#define DYNAMIC_ARRAY_DEFAULT_SIZE 16

//The default variable mapping size
#define VARIABLE_MAPPING_DEFAULT_SIZE 16

//Default length of the string is 64 characters
#define DEFAULT_DYNAMIC_STRING_LENGTH 64

//For the dynamic arrays/sets
#define NOT_FOUND -1

//Definitions for cycle counts on our known instructions
//Load cycle count is 1, we perform the real estimation
//later on in the scheduler
#define LOAD_CYCLE_COUNT 1
#define STORE_CYCLE_COUNT 2
#define UNSIGNED_INT_MULTIPLY_CYCLE_COUNT 3
#define SIGNED_INT_MULTIPLY_CYCLE_COUNT 3
#define SIGNED_INT_DIVIDE_CYCLE_COUNT 30
#define UNSIGNED_INT_DIVIDE_CYCLE_COUNT 30
#define DEFAULT_CYCLE_COUNT 1

#endif /* OLLIE_COMPILER_CONSTANTS_H */
