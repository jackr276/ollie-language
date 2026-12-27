# Makefile for OC
CC = gcc
CFLAGS = -Wall -Wextra -c -Wimplicit-fallthrough=0
CFLAGSLINK = -Wall -Wextra
TEST_SUITE_PATH = ./oc/compiler/test_suites
BUILD_SYSTEM_PATH = ./oc/compiler/build_system
LEX_PATH = ./oc/compiler/lexer
GRAPH_ANALYZER_PATH = ./oc/compiler/graph_analyzer
STACK_PATH = ./oc/compiler/utils/stack
STACK_DATA_AREA_PATH = ./oc/compiler/stack_data_area
ASSEMBLER_PATH = ./oc/compiler/assembler
SYMTAB_PATH = ./oc/compiler/symtab
STATIC_ANALYZER_PATH = ./oc/compiler/static_analyzer
PARSER_PATH = ./oc/compiler/parser
OPTION_PARSER_PATH = ./oc/compiler/utils/option_parser
TYPE_SYSTEM_PATH = ./oc/compiler/type_system
DEPENDENCY_GRAPH_PATH = ./oc/compiler/dependency_graph
DATA_DEPENDENCY_GRAPH_PATH = ./oc/compiler/data_dependency_graph
VARIABLE_MAPPING_PATH = ./oc/compiler/utils/variable_mapping
AST_PATH = ./oc/compiler/ast
BASIC_BLOCK_PATH = ./oc/compiler/utils/basic_block
CFG_PATH = ./oc/compiler/cfg
LOCAL_CONSTANT_PATH = ./oc/compiler/local_constant
OPTIMIZER_PATH = ./oc/compiler/optimizer
PREPROC_PATH = ./oc/compiler/preprocessor
POSTPROCESSOR_PATH = ./oc/compiler/postprocessor
DYNAMIC_ARRAY_PATH = ./oc/compiler/utils/dynamic_array
DYNAMIC_INTEGER_ARRAY_PATH = ./oc/compiler/utils/dynamic_integer_array
PARAMETER_RESULT_ARRAY_PATH = ./oc/compiler/utils/parameter_result_array
PHI_PARAMETER_ARRAY_PATH = ./oc/compiler/utils/phi_parameter_array
SIMULATOR_PATH = ./oc/compiler/utils/simulator
OLLIE_TOKEN_ARRAY_PATH = ./oc/compiler/utils/ollie_token_array
HASH_SET_PATH = ./oc/compiler/utils/hash_set
DYNAMIC_SET_PATH = ./oc/compiler/utils/dynamic_set
DYNAMIC_STRING_PATH = ./oc/compiler/utils/dynamic_string
VALUE_NUMBERING_TABLE_PATH = ./oc/compiler/utils/value_numbering_table
USE_COUNT_TRACKER_PATH = ./oc/compiler/utils/use_count_tracker
INSTRUCTION_PATH = ./oc/compiler/instruction
INSTRUCTION_SELECTOR_PATH = ./oc/compiler/instruction_selector
INSTRUCTION_SCHEDULER_PATH = ./oc/compiler/instruction_scheduler
REGISTER_ALLOCATOR_PATH = ./oc/compiler/register_allocator
INTERFERENCE_GRAPH_PATH = ./oc/compiler/interference_graph
JUMP_TABLE_PATH = ./oc/compiler/utils/jump_table
QUEUE_PATH = ./oc/compiler/utils/queue
SINGLE_FILE_TEST_DIRECTORY = ./oc/test_files/
MULTI_FILE_TEST_DIRECTORY = ./oc/multifile_test_programs/
OUTPUTTED_ASSEMBLY_DIR = ./oc/generated_assembly/
OUT_LOCAL = ./oc/out
OUT_CI = $$RUNNER_TEMP
PROGS = lexer_test symtab_test parser_test oc

# Input and output arrays
inputs := $(shell find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f -name "*.ol" | sort)

all: $(PROGS)

ltest: lexer_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/lexer_test

preproc_test: preprocessor_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/preprocessor_test -i -d -f

lexer_test: lexer.o lexer_test.o lexstack.o dynamic_string.o ollie_token_array.o
	$(CC) -o $(OUT_LOCAL)/lexer_test $(OUT_LOCAL)/lexer_test.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/ollie_token_array.o 

lexer_testd: lexerd.o lexer_testd.o lexstackd.o dynamic_stringd.o ollie_token_arrayd.o
	$(CC) -o $(OUT_LOCAL)/lexer_testd $(OUT_LOCAL)/lexer_testd.o $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/ollie_token_arrayd.o

lexer_test.o: $(TEST_SUITE_PATH)/lexer_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/lexer_test.c -o $(OUT_LOCAL)/lexer_test.o

lexer_testd.o: $(TEST_SUITE_PATH)/lexer_test.c
	$(CC) -g $(CFLAGS) $(TEST_SUITE_PATH)/lexer_test.c -o $(OUT_LOCAL)/lexer_testd.o

hash_set_test.o: $(TEST_SUITE_PATH)/hash_set_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/hash_set_test.c -o $(OUT_LOCAL)/hash_set_test.o

hash_set_testd.o: $(TEST_SUITE_PATH)/hash_set_test.c
	$(CC) $(CFLAGS) -g $(TEST_SUITE_PATH)/hash_set_test.c -o $(OUT_LOCAL)/hash_set_testd.o

preprocessor_test: preprocessor_test.o preprocessor.o symtab.o lexer.o build_system.o dependency_graph.o type_system.o lexstack.o lightstack.o stack_data_area.o dynamic_array.o hash_set.o dynamic_integer_array.o heap_queue.o heapstack.o jump_table.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o option_parser.o
	$(CC) -o $(OUT_LOCAL)/preprocessor_test $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/preprocessor_test.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/option_parser.o

preprocessor_testd: preprocessor_testd.o preprocessord.o symtabd.o lexerd.o build_systemd.o dependency_graphd.o type_systemd.o lexstackd.o lightstackd.o stack_data_aread.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o heap_queued.o heapstackd.o jump_tabled.o dynamic_stringd.o nesting_stackd.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o option_parserd.o
	$(CC) -o $(OUT_LOCAL)/preprocessor_testd $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/preprocessor_testd.o $(OUT_LOCAL)/preprocessord.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/heapstackd.o $(OUT_LOCAL)/jump_tabled.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/option_parserd.o

preprocessor_test.o: $(TEST_SUITE_PATH)/preprocessor_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/preprocessor_test.c -o $(OUT_LOCAL)/preprocessor_test.o

preprocessor_testd.o: $(TEST_SUITE_PATH)/preprocessor_test.c
	$(CC) $(CFLAGS) -g $(TEST_SUITE_PATH)/preprocessor_test.c -o $(OUT_LOCAL)/preprocessor_testd.o

graph_analyzer.o: $(GRAPH_ANALYZER_PATH)/graph_analyzer.c
	$(CC) $(CFLAGS) $(GRAPH_ANALYZER_PATH)/graph_analyzer.c -o $(OUT_LOCAL)/graph_analyzer.o

graph_analyzerd.o: $(GRAPH_ANALYZER_PATH)/graph_analyzer.c
	$(CC) $(CFLAGS) -g $(GRAPH_ANALYZER_PATH)/graph_analyzer.c -o $(OUT_LOCAL)/graph_analyzerd.o

lexer.o: $(LEX_PATH)/lexer.c
	$(CC) $(CFLAGS) $(LEX_PATH)/lexer.c -o $(OUT_LOCAL)/lexer.o

lexerd.o: $(LEX_PATH)/lexer.c
	$(CC) -g $(CFLAGS) $(LEX_PATH)/lexer.c -o $(OUT_LOCAL)/lexerd.o

build_system.o: $(BUILD_SYSTEM_PATH)/build_system.c
	$(CC) $(CFLAGS) $(BUILD_SYSTEM_PATH)/build_system.c -o $(OUT_LOCAL)/build_system.o

build_systemd.o: $(BUILD_SYSTEM_PATH)/build_system.c
	$(CC) -g $(CFLAGS) $(BUILD_SYSTEM_PATH)/build_system.c -o $(OUT_LOCAL)/build_systemd.o

dependency_graph.o: $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c
	$(CC) $(CFLAGS) $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c -o $(OUT_LOCAL)/dependency_graph.o

dependency_graphd.o: $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c
	$(CC) $(CFLAGS) -g $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c -o $(OUT_LOCAL)/dependency_graphd.o

heapstack.o: $(STACK_PATH)/heapstack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/heapstack.c -o $(OUT_LOCAL)/heapstack.o

heapstackd.o: $(STACK_PATH)/heapstack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/heapstack.c -o $(OUT_LOCAL)/heapstackd.o

nesting_stack.o: $(STACK_PATH)/nesting_stack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/nesting_stack.c -o $(OUT_LOCAL)/nesting_stack.o

nesting_stackd.o: $(STACK_PATH)/nesting_stack.c
	$(CC) $(CFLAGS) -g $(STACK_PATH)/nesting_stack.c -o $(OUT_LOCAL)/nesting_stackd.o

local_constant.o: $(LOCAL_CONSTANT_PATH)/local_constant.c
	$(CC) $(CFLAGS) $(LOCAL_CONSTANT_PATH)/local_constant.c -o $(OUT_LOCAL)/local_constant.o

local_constantd.o: $(LOCAL_CONSTANT_PATH)/local_constant.c
	$(CC) $(CFLAGS) -g $(LOCAL_CONSTANT_PATH)/local_constant.c -o $(OUT_LOCAL)/local_constantd.o

heap_queue.o: $(QUEUE_PATH)/heap_queue.c
	$(CC) $(CFLAGS) $(QUEUE_PATH)/heap_queue.c -o $(OUT_LOCAL)/heap_queue.o

heap_queued.o: $(QUEUE_PATH)/heap_queue.c
	$(CC) $(CFLAGS) -g $(QUEUE_PATH)/heap_queue.c -o $(OUT_LOCAL)/heap_queued.o

min_priority_queue.o: $(QUEUE_PATH)/min_priority_queue.c
	$(CC) $(CFLAGS) $(QUEUE_PATH)/min_priority_queue.c -o $(OUT_LOCAL)/min_priority_queue.o

min_priority_queued.o: $(QUEUE_PATH)/min_priority_queue.c
	$(CC) -g $(CFLAGS) $(QUEUE_PATH)/min_priority_queue.c -o $(OUT_LOCAL)/min_priority_queued.o

max_priority_queue.o: $(QUEUE_PATH)/max_priority_queue.c
	$(CC) $(CFLAGS) $(QUEUE_PATH)/max_priority_queue.c -o $(OUT_LOCAL)/max_priority_queue.o

max_priority_queued.o: $(QUEUE_PATH)/max_priority_queue.c
	$(CC) -g $(CFLAGS) $(QUEUE_PATH)/max_priority_queue.c -o $(OUT_LOCAL)/max_priority_queued.o

dynamic_array.o: $(DYNAMIC_ARRAY_PATH)/dynamic_array.c
	$(CC) $(CFLAGS) $(DYNAMIC_ARRAY_PATH)/dynamic_array.c -o $(OUT_LOCAL)/dynamic_array.o

dynamic_arrayd.o: $(DYNAMIC_ARRAY_PATH)/dynamic_array.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_ARRAY_PATH)/dynamic_array.c -o $(OUT_LOCAL)/dynamic_arrayd.o

dynamic_integer_array.o: $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c
	$(CC) $(CFLAGS) $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c -o $(OUT_LOCAL)/dynamic_integer_array.o

dynamic_integer_arrayd.o: $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c -o $(OUT_LOCAL)/dynamic_integer_arrayd.o

value_numbering_table.o: $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c
	$(CC) $(CFLAGS) $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c -o $(OUT_LOCAL)/value_numbering_table.o

value_numbering_tabled.o: $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c
	$(CC) $(CFLAGS) -g $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c -o $(OUT_LOCAL)/value_numbering_tabled.o

variable_mapping.o: $(VARIABLE_MAPPING_PATH)/variable_mapping.c
	$(CC) $(CFLAGS) $(VARIABLE_MAPPING_PATH)/variable_mapping.c -o $(OUT_LOCAL)/variable_mapping.o

variable_mappingd.o: $(VARIABLE_MAPPING_PATH)/variable_mapping.c
	$(CC) $(CFLAGS) -g $(VARIABLE_MAPPING_PATH)/variable_mapping.c -o $(OUT_LOCAL)/variable_mappingd.o

parameter_result_array.o: $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c
	$(CC) $(CFLAGS) $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c -o $(OUT_LOCAL)/parameter_result_array.o

parameter_result_arrayd.o: $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c
	$(CC) $(CFLAGS) -g $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c -o $(OUT_LOCAL)/parameter_result_arrayd.o

phi_parameter_array.o: $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c
	$(CC) $(CFLAGS) $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c -o $(OUT_LOCAL)/phi_parameter_array.o

phi_parameter_arrayd.o: $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c
	$(CC) $(CFLAGS) -g $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c -o $(OUT_LOCAL)/phi_parameter_arrayd.o

dynamic_set.o: $(DYNAMIC_SET_PATH)/dynamic_set.c
	$(CC) $(CFLAGS) $(DYNAMIC_SET_PATH)/dynamic_set.c -o $(OUT_LOCAL)/dynamic_set.o

dynamic_setd.o: $(DYNAMIC_SET_PATH)/dynamic_set.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_SET_PATH)/dynamic_set.c -o $(OUT_LOCAL)/dynamic_setd.o

hash_set.o: $(HASH_SET_PATH)/hash_set.c
	$(CC) $(CFLAGS) $(HASH_SET_PATH)/hash_set.c -o $(OUT_LOCAL)/hash_set.o

hash_setd.o: $(HASH_SET_PATH)/hash_set.c
	$(CC) $(CFLAGS) -g $(HASH_SET_PATH)/hash_set.c -o $(OUT_LOCAL)/hash_setd.o

ollie_token_array.o: $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c
	$(CC) $(CFLAGS) $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c -o $(OUT_LOCAL)/ollie_token_array.o

ollie_token_arrayd.o: $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c
	$(CC) $(CFLAGS) -g $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c -o $(OUT_LOCAL)/ollie_token_arrayd.o


lexstack.o: $(STACK_PATH)/lexstack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/lexstack.c -o $(OUT_LOCAL)/lexstack.o

lexstackd.o: $(STACK_PATH)/lexstack.c
	$(CC) $(CFLAGS) -g $(STACK_PATH)/lexstack.c -o $(OUT_LOCAL)/lexstackd.o

lightstack.o: $(STACK_PATH)/lightstack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/lightstack.c -o $(OUT_LOCAL)/lightstack.o

lightstackd.o: $(STACK_PATH)/lightstack.c
	$(CC) $(CFLAGS) -g $(STACK_PATH)/lightstack.c -o $(OUT_LOCAL)/lightstackd.o

dynamic_string.o: $(DYNAMIC_STRING_PATH)/dynamic_string.c
	$(CC) $(CFLAGS) $(DYNAMIC_STRING_PATH)/dynamic_string.c -o $(OUT_LOCAL)/dynamic_string.o

dynamic_stringd.o: $(DYNAMIC_STRING_PATH)/dynamic_string.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_STRING_PATH)/dynamic_string.c -o $(OUT_LOCAL)/dynamic_stringd.o

ast.o: $(AST_PATH)/ast.c
	$(CC) $(CFLAGS) $(AST_PATH)/ast.c -o $(OUT_LOCAL)/ast.o

astd.o: $(AST_PATH)/ast.c
	$(CC) -g $(CFLAGS) $(AST_PATH)/ast.c -o $(OUT_LOCAL)/astd.o

preprocessor.o: $(PREPROC_PATH)/preprocessor.c
	$(CC) $(CFLAGS) $(PREPROC_PATH)/preprocessor.c -o $(OUT_LOCAL)/preprocessor.o

preprocessord.o: $(PREPROC_PATH)/preprocessor.c
	$(CC) $(CFLAGS) -g $(PREPROC_PATH)/preprocessor.c -o $(OUT_LOCAL)/preprocessord.o

postprocessor.o: $(POSTPROCESSOR_PATH)/postprocessor.c
	$(CC) $(CFLAGS) $(POSTPROCESSOR_PATH)/postprocessor.c -o $(OUT_LOCAL)/postprocessor.o

postprocessord.o: $(POSTPROCESSOR_PATH)/postprocessor.c
	$(CC) $(CFLAGS) -g $(POSTPROCESSOR_PATH)/postprocessor.c -o $(OUT_LOCAL)/postprocessord.o

stack_data_area.o: $(STACK_DATA_AREA_PATH)/stack_data_area.c
	$(CC) $(CFLAGS) $(STACK_DATA_AREA_PATH)/stack_data_area.c -o $(OUT_LOCAL)/stack_data_area.o

stack_data_aread.o: $(STACK_DATA_AREA_PATH)/stack_data_area.c
	$(CC) $(CFLAGS) -g $(STACK_DATA_AREA_PATH)/stack_data_area.c -o $(OUT_LOCAL)/stack_data_aread.o

stack_data_area_test.o: $(TEST_SUITE_PATH)/stack_data_area_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/stack_data_area_test.c -o $(OUT_LOCAL)/stack_data_area_test.o

stack_data_area_testd.o: $(TEST_SUITE_PATH)/stack_data_area_test.c
	$(CC) $(CFLAGS) -g $(TEST_SUITE_PATH)/stack_data_area_test.c -o $(OUT_LOCAL)/stack_data_area_testd.o

interference_graph_test.o: $(TEST_SUITE_PATH)/interference_graph_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/interference_graph_test.c -o $(OUT_LOCAL)/interference_graph_test.o

interference_graph_testd.o: $(TEST_SUITE_PATH)/interference_graph_test.c
	$(CC) $(CFLAGS) -g $(TEST_SUITE_PATH)/interference_graph_test.c -o $(OUT_LOCAL)/interference_graph_testd.o

symtab.o: $(SYMTAB_PATH)/symtab.c
	$(CC) $(CFLAGS) $(SYMTAB_PATH)/symtab.c -o $(OUT_LOCAL)/symtab.o

symtabd.o: $(SYMTAB_PATH)/symtab.c
	$(CC) -g $(CFLAGS) $(SYMTAB_PATH)/symtab.c -o $(OUT_LOCAL)/symtabd.o

jump_table.o: $(JUMP_TABLE_PATH)/jump_table.c
	$(CC) $(CFLAGS) $(JUMP_TABLE_PATH)/jump_table.c -o $(OUT_LOCAL)/jump_table.o

jump_tabled.o: $(JUMP_TABLE_PATH)/jump_table.c
	$(CC) $(CFLAGS) -g $(JUMP_TABLE_PATH)/jump_table.c -o $(OUT_LOCAL)/jump_tabled.o

cfg.o: $(CFG_PATH)/cfg.c
	$(CC) $(CFLAGS) $(CFG_PATH)/cfg.c -o $(OUT_LOCAL)/cfg.o

cfgd.o: $(CFG_PATH)/cfg.c
	$(CC) -g $(CFLAGS) $(CFG_PATH)/cfg.c -o $(OUT_LOCAL)/cfgd.o

simulator.o: $(SIMULATOR_PATH)/simulator.c
	$(CC) $(CFLAGS) $(SIMULATOR_PATH)/simulator.c -o $(OUT_LOCAL)/simulator.o

simulatord.o: $(SIMULATOR_PATH)/simulator.c
	$(CC) -g $(CFLAGS) $(SIMULATOR_PATH)/simulator.c -o $(OUT_LOCAL)/simulatord.o

basic_block.o: $(BASIC_BLOCK_PATH)/basic_block.c
	$(CC) $(CFLAGS) $(BASIC_BLOCK_PATH)/basic_block.c -o $(OUT_LOCAL)/basic_block.o

basic_blockd.o: $(BASIC_BLOCK_PATH)/basic_block.c
	$(CC) $(CFLAGS) -g $(BASIC_BLOCK_PATH)/basic_block.c -o $(OUT_LOCAL)/basic_blockd.o

static_analyzer.o: $(STATIC_ANALYZER_PATH)/static_analyzer.c
	$(CC) $(CFLAGS) $(STATIC_ANALYZER_PATH)/static_analyzer.c -o $(OUT_LOCAL)/static_analyzer.o

static_analyzerd.o: $(STATIC_ANALYZER_PATH)/static_analyzer.c
	$(CC) $(CFLAGS) -g $(STATIC_ANALYZER_PATH)/static_analyzer.c -o $(OUT_LOCAL)/static_analyzerd.o

optimizer.o: $(OPTIMIZER_PATH)/optimizer.c
	$(CC) $(CFLAGS) $(OPTIMIZER_PATH)/optimizer.c -o $(OUT_LOCAL)/optimizer.o

optimizerd.o: $(OPTIMIZER_PATH)/optimizer.c
	$(CC) $(CFLAGS) -g $(OPTIMIZER_PATH)/optimizer.c -o $(OUT_LOCAL)/optimizerd.o

instruction_selector.o: $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c
	$(CC) $(CFLAGS) $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c -o $(OUT_LOCAL)/instruction_selector.o

instruction_selectord.o: $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c
	$(CC) $(CFLAGS) -g $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c -o $(OUT_LOCAL)/instruction_selectord.o

use_count_tracker.o: $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c
	$(CC) $(CFLAGS) $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c -o $(OUT_LOCAL)/use_count_tracker.o

use_count_trackerd.o: $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c
	$(CC) $(CFLAGS) -g $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c -o $(OUT_LOCAL)/use_count_trackerd.o

instruction_scheduler.o: $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c
	$(CC) $(CFLAGS) $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c -o $(OUT_LOCAL)/instruction_scheduler.o

instruction_schedulerd.o: $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c
	$(CC) $(CFLAGS) -g $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c -o $(OUT_LOCAL)/instruction_schedulerd.o

register_allocator.o: $(REGISTER_ALLOCATOR_PATH)/register_allocator.c
	$(CC) $(CFLAGS) $(REGISTER_ALLOCATOR_PATH)/register_allocator.c -o $(OUT_LOCAL)/register_allocator.o

register_allocatord.o: $(REGISTER_ALLOCATOR_PATH)/register_allocator.c
	$(CC) $(CFLAGS) -g $(REGISTER_ALLOCATOR_PATH)/register_allocator.c -o $(OUT_LOCAL)/register_allocatord.o

assembler.o: $(ASSEMBLER_PATH)/assembler.c
	$(CC) $(CFLAGS) $(ASSEMBLER_PATH)/assembler.c -o $(OUT_LOCAL)/assembler.o

assemblerd.o: $(ASSEMBLER_PATH)/assembler.c
	$(CC) $(CFLAGS) -g $(ASSEMBLER_PATH)/assembler.c -o $(OUT_LOCAL)/assemblerd.o

interference_graph.o: $(INTERFERENCE_GRAPH_PATH)/interference_graph.c
	$(CC) $(CFLAGS) $(INTERFERENCE_GRAPH_PATH)/interference_graph.c -o $(OUT_LOCAL)/interference_graph.o

interference_graphd.o: $(INTERFERENCE_GRAPH_PATH)/interference_graph.c
	$(CC) $(CFLAGS) -g $(INTERFERENCE_GRAPH_PATH)/interference_graph.c -o $(OUT_LOCAL)/interference_graphd.o

type_system.o: $(TYPE_SYSTEM_PATH)/type_system.c
	$(CC) $(CFLAGS) $(TYPE_SYSTEM_PATH)/type_system.c -o $(OUT_LOCAL)/type_system.o

type_systemd.o: $(TYPE_SYSTEM_PATH)/type_system.c
	$(CC) -g $(CFLAGS) $(TYPE_SYSTEM_PATH)/type_system.c -o $(OUT_LOCAL)/type_systemd.o

parser.o: $(PARSER_PATH)/parser.c
	$(CC) $(CFLAGS) $(PARSER_PATH)/parser.c -o $(OUT_LOCAL)/parser.o

parserd.o: $(PARSER_PATH)/parser.c
	$(CC) -g $(CFLAGS) $(PARSER_PATH)/parser.c -o $(OUT_LOCAL)/parserd.o

option_parser.o: $(OPTION_PARSER_PATH)/option_parser.c
	$(CC) $(CFLAGS) $(OPTION_PARSER_PATH)/option_parser.c -o $(OUT_LOCAL)/option_parser.o

option_parserd.o: $(OPTION_PARSER_PATH)/option_parser.c
	$(CC) -g $(CFLAGS) $(OPTION_PARSER_PATH)/option_parser.c -o $(OUT_LOCAL)/option_parserd.o

symtab_test.o: $(TEST_SUITE_PATH)/symtab_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/symtab_test.c -o $(OUT_LOCAL)/symtab_test.o

symtab_testd.o: $(TEST_SUITE_PATH)/symtab_test.c
	$(CC) -g $(CFLAGS) $(TEST_SUITE_PATH)/symtab_test.c -o $(OUT_LOCAL)/symtab_testd.o

dynamic_array_test.o: $(TEST_SUITE_PATH)/dynamic_array_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/dynamic_array_test.c -o $(OUT_LOCAL)/dynamic_array_test.o

dynamic_array_testd.o: $(TEST_SUITE_PATH)/dynamic_array_test.c
	$(CC) $(CFLAGS) -g $(TEST_SUITE_PATH)/dynamic_array_test.c -o $(OUT_LOCAL)/dynamic_array_testd.o

dynamic_set_test.o: $(TEST_SUITE_PATH)/dynamic_set_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/dynamic_set_test.c -o $(OUT_LOCAL)/dynamic_set_test.o

dynamic_set_testd.o: $(TEST_SUITE_PATH)/dynamic_set_test.c
	$(CC) $(CFLAGS) -g $(TEST_SUITE_PATH)/dynamic_set_test.c -o $(OUT_LOCAL)/dynamic_set_testd.o

priority_queue_test.o: $(TEST_SUITE_PATH)/priority_queue_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/priority_queue_test.c -o $(OUT_LOCAL)/priority_queue_test.o

priority_queue_testd.o: $(TEST_SUITE_PATH)/priority_queue_test.c
	$(CC) -g $(CFLAGS) $(TEST_SUITE_PATH)/priority_queue_test.c -o $(OUT_LOCAL)/priority_queue_testd.o

dynamic_string_test.o: $(TEST_SUITE_PATH)/dynamic_string_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/dynamic_string_test.c -o $(OUT_LOCAL)/dynamic_string_test.o

dynamic_string_testd.o: $(TEST_SUITE_PATH)/dynamic_string_test.c
	$(CC) $(CFLAGS) -g $(TEST_SUITE_PATH)/dynamic_string_test.c -o $(OUT_LOCAL)/dynamic_string_testd.o

dynamic_string_test: dynamic_string_test.o dynamic_string.o
	$(CC) -o $(OUT_LOCAL)/dynamic_string_test $(OUT_LOCAL)/dynamic_string_test.o $(OUT_LOCAL)/dynamic_string.o

dynamic_string_testd: dynamic_string_testd.o dynamic_stringd.o
	$(CC) -o $(OUT_LOCAL)/dynamic_string_testd $(OUT_LOCAL)/dynamic_string_testd.o $(OUT_LOCAL)/dynamic_stringd.o

dynamic_array_test: dynamic_array_test.o dynamic_array.o hash_set.o dynamic_integer_array.o
	$(CC) -o $(OUT_LOCAL)/dynamic_array_test $(OUT_LOCAL)/dynamic_array_test.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o

dynamic_array_testd: dynamic_array_testd.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o
	$(CC) -o $(OUT_LOCAL)/dynamic_array_testd $(OUT_LOCAL)/dynamic_array_testd.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o

dynamic_set_test: dynamic_set_test.o dynamic_set.o
	$(CC) -o $(OUT_LOCAL)/dynamic_set_test $(OUT_LOCAL)/dynamic_set_test.o $(OUT_LOCAL)/dynamic_set.o

dynamic_set_testd: dynamic_set_testd.o dynamic_setd.o
	$(CC) -o $(OUT_LOCAL)/dynamic_set_testd $(OUT_LOCAL)/dynamic_set_testd.o $(OUT_LOCAL)/dynamic_setd.o

parser_test.o: $(TEST_SUITE_PATH)/parser_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/parser_test.c -o $(OUT_LOCAL)/parser_test.o

parser_testd.o: $(TEST_SUITE_PATH)/parser_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/parser_test.c -o $(OUT_LOCAL)/parser_testd.o

priority_queue_test: priority_queue_test.o max_priority_queue.o min_priority_queue.o heap_queue.o
	$(CC) -o $(OUT_LOCAL)/priority_queue_test $(OUT_LOCAL)/priority_queue_test.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/max_priority_queue.o $(OUT_LOCAL)/min_priority_queue.o

priority_queue_testd: priority_queue_testd.o max_priority_queued.o min_priority_queued.o heap_queued.o
	$(CC) -o $(OUT_LOCAL)/priority_queue_testd $(OUT_LOCAL)/priority_queue_testd.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/max_priority_queued.o $(OUT_LOCAL)/min_priority_queued.o

data_dependency_graph.o : $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c
	$(CC) $(CFLAGS) $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c -o $(OUT_LOCAL)/data_dependency_graph.o

data_dependency_graphd.o : $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c
	$(CC) -g $(CFLAGS) $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c -o $(OUT_LOCAL)/data_dependency_graphd.o

compiler.o: ./oc/compiler/compiler.c 
	$(CC) $(CFLAGS) -o $(OUT_LOCAL)/compiler.o ./oc/compiler/compiler.c

compilerd.o: ./oc/compiler/compiler.c 
	$(CC) $(CFLAGS) -g -o $(OUT_LOCAL)/compilerd.o ./oc/compiler/compiler.c

instruction.o: $(INSTRUCTION_PATH)/instruction.c
	$(CC) $(CFLAGS) -o $(OUT_LOCAL)/instruction.o $(INSTRUCTION_PATH)/instruction.c

instructiond.o: $(INSTRUCTION_PATH)/instruction.c
	$(CC) $(CFLAGS) -g -o $(OUT_LOCAL)/instructiond.o $(INSTRUCTION_PATH)/instruction.c

front_end_test.o: $(TEST_SUITE_PATH)/front_end_test.c
	$(CC) $(CFLAGS) -o $(OUT_LOCAL)/front_end_test.o $(TEST_SUITE_PATH)/front_end_test.c

front_end_testd.o: $(TEST_SUITE_PATH)/front_end_test.c
	$(CC) $(CFLAGS) -g  -o $(OUT_LOCAL)/front_end_testd.o $(TEST_SUITE_PATH)/front_end_test.c

middle_end_test.o: $(TEST_SUITE_PATH)/middle_end_test.c
	$(CC) $(CFLAGS) -o $(OUT_LOCAL)/middle_end_test.o $(TEST_SUITE_PATH)/middle_end_test.c

instruction_selector_test.o: $(TEST_SUITE_PATH)/instruction_selector_test.c
	$(CC) $(CFLAGS) -o $(OUT_LOCAL)/instruction_selector_test.o $(TEST_SUITE_PATH)/instruction_selector_test.c

memory_checker.o: $(TEST_SUITE_PATH)/memory_test.c
	$(CC) $(CFLAGS) -pthread -o $(OUT_LOCAL)/memory_checker.o $(TEST_SUITE_PATH)/memory_test.c

ollie_run_validator.o: $(TEST_SUITE_PATH)/ollie_run_validator.c
	$(CC) $(CFLAGS) -pthread -o $(OUT_LOCAL)/ollie_run_validator.o $(TEST_SUITE_PATH)/ollie_run_validator.c

instruction_selector_testd.o: $(TEST_SUITE_PATH)/instruction_selector_test.c
	$(CC) $(CFLAGS) -g -o $(OUT_LOCAL)/instruction_selector_testd.o $(TEST_SUITE_PATH)/instruction_selector_test.c

middle_end_testd.o: $(TEST_SUITE_PATH)/middle_end_test.c
	$(CC) $(CFLAGS) -g -o $(OUT_LOCAL)/middle_end_testd.o $(TEST_SUITE_PATH)/middle_end_test.c

parser_test: parser.o option_parser.o lexer.o build_system.o dependency_graph.o parser_test.o symtab.o lexstack.o heapstack.o type_system.o ast.o heap_queue.o lightstack.o dynamic_array.o hash_set.o dynamic_integer_array.o stack_data_area.o instruction.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o preprocessor.o parameter_result_array.o phi_parameter_array.o
	$(CC) -o $(OUT_LOCAL)/parser_test $(OUT_LOCAL)/parser_test.o $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o

parser_test_debug: parserd.o option_parserd.o lexerd.o build_systemd.o dependency_graphd.o parser_testd.o symtabd.o lexstack.o heapstackd.o type_systemd.o astd.o heap_queued.o lightstackd.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o stack_data_aread.o instructiond.o dynamic_stringd.o nesting_stackd.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o preprocessord.o parameter_result_arrayd.o phi_parameter_arrayd.o
	$(CC) -g -o $(OUT_LOCAL)/parser_test_debug $(OUT_LOCAL)/parser_testd.o $(OUT_LOCAL)/parserd.o $(OUT_LOCAL)/option_parserd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/heapstackd.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/astd.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/preprocessord.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o

symtab_test: symtab.o symtab_test.o lexer.o build_system.o dependency_graph.o type_system.o lexstack.o lightstack.o stack_data_area.o dynamic_array.o hash_set.o dynamic_integer_array.o heap_queue.o heapstack.o jump_table.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o
	$(CC) -o $(OUT_LOCAL)/symtab_test $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/symtab_test.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o

symtab_testd: symtabd.o symtab_testd.o lexerd.o build_systemd.o dependency_graphd.o type_systemd.o lexstackd.o lightstackd.o stack_data_aread.o instructiond.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o dynamic_stringd.o nesting_stackd.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o
	$(CC) -o $(OUT_LOCAL)/symtab_testd $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/symtab_testd.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o

hash_set_test: hash_set_test.o symtab.o lexer.o build_system.o dependency_graph.o type_system.o lexstack.o lightstack.o stack_data_area.o dynamic_array.o hash_set.o dynamic_integer_array.o heap_queue.o heapstack.o jump_table.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o basic_block.o instruction.o parameter_result_array.o phi_parameter_array.o
	$(CC) -o $(OUT_LOCAL)/hash_set_test $(OUT_LOCAL)/hash_set_test.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o

hash_set_testd: hash_set_testd.o symtabd.o lexerd.o build_systemd.o dependency_graphd.o type_systemd.o lexstackd.o lightstackd.o stack_data_aread.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o heap_queued.o heapstackd.o jump_tabled.o dynamic_stringd.o nesting_stackd.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o basic_blockd.o instructiond.o parameter_result_arrayd.o phi_parameter_arrayd.o
	$(CC) -o $(OUT_LOCAL)/hash_set_testd $(OUT_LOCAL)/hash_set_testd.o $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/heapstackd.o $(OUT_LOCAL)/jump_tabled.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/basic_blockd.o $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/parameter_result_arrayd.o $(OUT_LOCAL)/phi_parameter_arrayd.o

stack_data_area_test: stack_data_area_test.o type_system.o lexstack.o lightstack.o symtab.o lexer.o build_system.o dependency_graph.o instruction.o stack_data_area.o dynamic_array.o hash_set.o dynamic_integer_array.o ast.o cfg.o basic_block.o variable_mapping.o static_analyzer.o parser.o option_parser.o heap_queue.o heapstack.o jump_table.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o preprocessor.o local_constant.o parameter_result_array.o phi_parameter_array.o graph_analyzer.o
	$(CC) -o $(OUT_LOCAL)/stack_data_area_test $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/stack_data_area_test.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/cfg.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/variable_mapping.o $(OUT_LOCAL)/static_analyzer.o $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/local_constant.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o $(OUT_LOCAL)/graph_analyzer.o
	
stack_data_area_testd: stack_data_area_testd.o type_systemd.o lexstackd.o lightstackd.o symtabd.o lexerd.o build_systemd.o dependency_graphd.o instructiond.o stack_data_aread.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o astd.o cfgd.o basic_blockd.o variable_mappingd.o static_analyzerd.o parserd.o option_parserd.o heap_queued.o heapstackd.o jump_tabled.o dynamic_stringd.o nesting_stackd.o min_priority_queue.o dynamic_setd.o ollie_token_arrayd.o preprocessord.o local_constantd.o parameter_result_arrayd.o phi_parameter_arrayd.o graph_analyzerd.o
	$(CC) -o $(OUT_LOCAL)/stack_data_area_testd $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/stack_data_area_testd.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/astd.o $(OUT_LOCAL)/cfgd.o $(OUT_LOCAL)/basic_blockd.o $(OUT_LOCAL)/variable_mappingd.o $(OUT_LOCAL)/static_analyzerd.o $(OUT_LOCAL)/parserd.o $(OUT_LOCAL)/option_parserd.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/heapstackd.o $(OUT_LOCAL)/jump_tabled.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/preprocessord.o $(OUT_LOCAL)/local_constantd.o $(OUT_LOCAL)/parameter_result_arrayd.o $(OUT_LOCAL)/phi_parameter_arrayd.o $(OUT_LOCAL)/graph_analyzerd.o

interference_graph_tester: parser.o option_parser.o lexer.o build_system.o dependency_graph.o symtab.o heapstack.o type_system.o ast.o cfg.o basic_block.o static_analyzer.o variable_mapping.o lexstack.o instruction.o heap_queue.o dynamic_array.o hash_set.o dynamic_integer_array.o lightstack.o optimizer.o instruction_selector.o simulator.o use_count_tracker.o jump_table.o stack_data_area.o interference_graph.o interference_graph_test.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o preprocessor.o local_constant.o parameter_result_array.o phi_parameter_array.o value_numbering_table.o graph_analyzer.o
	$(CC) -o $(OUT_LOCAL)/interference_graph_test $(OUT_LOCAL)/interference_graph_test.o $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/cfg.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/static_analyzer.o $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/optimizer.o $(OUT_LOCAL)/instruction_selector.o $(OUT_LOCAL)/simulator.o $(OUT_LOCAL)/use_count_tracker.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/interference_graph.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/local_constant.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o $(OUT_LOCAL)/value_numbering_table.o $(OUT_LOCAL)/graph_analyzer.o $(OUT_LOCAL)/variable_mapping.o

front_end_test: front_end_test.o parser.o option_parser.o lexer.o build_system.o dependency_graph.o symtab.o heapstack.o type_system.o ast.o cfg.o basic_block.o variable_mapping.o static_analyzer.o lexstack.o instruction.o heap_queue.o preprocessor.o dynamic_array.o hash_set.o dynamic_integer_array.o lightstack.o jump_table.o stack_data_area.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o local_constant.o parameter_result_array.o phi_parameter_array.o graph_analyzer.o
	$(CC) -o $(OUT_LOCAL)/front_end_test $(OUT_LOCAL)/front_end_test.o $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/cfg.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/variable_mapping.o $(OUT_LOCAL)/static_analyzer.o  $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/local_constant.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o $(OUT_LOCAL)/graph_analyzer.o

front_end_testd: front_end_testd.o parser.o option_parser.o lexer.o build_system.o dependency_graph.o symtab.o heapstack.o type_system.o ast.o cfg.o basic_block.o variable_mapping.o static_analyzer.o lexstack.o instructiond.o heap_queue.o dynamic_array.o hash_set.o dynamic_integer_array.o lightstack.o jump_tabled.o stack_data_aread.o dynamic_stringd.o nesting_stackd.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o preprocessord.o local_constantd.o parameter_result_arrayd.o phi_parameter_arrayd.o graph_analyzerd.o
	$(CC) -o $(OUT_LOCAL)/front_end_testd $(OUT_LOCAL)/front_end_test.o $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/cfg.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/variable_mapping.o $(OUT_LOCAL)/static_analyzer.o  $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/preprocessord.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/jump_tabled.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/local_constantd.o $(OUT_LOCAL)/parameter_result_arrayd.o $(OUT_LOCAL)/phi_parameter_arrayd.o $(OUT_LOCAL)/graph_analyzerd.o

middle_end_test: middle_end_test.o parser.o option_parser.o lexer.o build_system.o dependency_graph.o symtab.o heapstack.o type_system.o ast.o cfg.o basic_block.o variable_mapping.o static_analyzer.o lexstack.o instruction.o heap_queue.o preprocessor.o dynamic_array.o hash_set.o dynamic_integer_array.o lightstack.o jump_table.o optimizer.o stack_data_area.o dynamic_string.o nesting_stack.o min_priority_queue.o dynamic_set.o ollie_token_array.o preprocessor.o local_constant.o parameter_result_array.o phi_parameter_array.o value_numbering_table.o data_dependency_graph.o graph_analyzer.o
	$(CC) -o $(OUT_LOCAL)/middle_end_test $(OUT_LOCAL)/middle_end_test.o $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/cfg.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/variable_mapping.o $(OUT_LOCAL)/static_analyzer.o $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/optimizer.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/local_constant.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o $(OUT_LOCAL)/value_numbering_table.o $(OUT_LOCAL)/data_dependency_graph.o $(OUT_LOCAL)/graph_analyzer.o

middle_end_testd: middle_end_testd.o parserd.o option_parserd.o lexerd.o build_systemd.o dependency_graphd.o symtabd.o heapstackd.o type_systemd.o astd.o cfgd.o basic_blockd.o variable_mappingd.o static_analyzerd.o lexstackd.o instructiond.o heap_queued.o preprocessord.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o lightstackd.o jump_tabled.o optimizerd.o stack_data_aread.o dynamic_stringd.o nesting_stackd.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o preprocessord.o local_constantd.o parameter_result_arrayd.o phi_parameter_arrayd.o value_numbering_tabled.o data_dependency_graphd.o graph_analyzerd.o
	$(CC) -o $(OUT_LOCAL)/middle_end_testd $(OUT_LOCAL)/middle_end_testd.o $(OUT_LOCAL)/parserd.o $(OUT_LOCAL)/option_parserd.o $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/heapstackd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/astd.o $(OUT_LOCAL)/cfgd.o $(OUT_LOCAL)/basic_blockd.o $(OUT_LOCAL)/variable_mappingd.o $(OUT_LOCAL)/static_analyzerd.o $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/preprocessord.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/optimizerd.o $(OUT_LOCAL)/jump_tabled.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/local_constantd.o $(OUT_LOCAL)/parameter_result_arrayd.o $(OUT_LOCAL)/phi_parameter_arrayd.o $(OUT_LOCAL)/value_numbering_tabled.o $(OUT_LOCAL)/data_dependency_graphd.o $(OUT_LOCAL)/graph_analyzerd.o

instruction_selector_test: parser.o option_parser.o lexer.o build_system.o dependency_graph.o symtab.o heapstack.o type_system.o ast.o cfg.o basic_block.o static_analyzer.o lexstack.o instruction.o heap_queue.o preprocessor.o dynamic_array.o hash_set.o dynamic_integer_array.o lightstack.o jump_table.o optimizer.o stack_data_area.o dynamic_string.o nesting_stack.o instruction_selector.o simulator.o use_count_tracker.o instruction_selector_test.o min_priority_queue.o dynamic_set.o ollie_token_array.o local_constant.o parameter_result_array.o phi_parameter_array.o value_numbering_table.o data_dependency_graph.o graph_analyzer.o variable_mapping.o
	$(CC) -o $(OUT_LOCAL)/instruction_selector_test $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/cfg.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/static_analyzer.o $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/optimizer.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/instruction_selector.o $(OUT_LOCAL)/simulator.o $(OUT_LOCAL)/use_count_tracker.o $(OUT_LOCAL)/instruction_selector_test.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/local_constant.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o $(OUT_LOCAL)/value_numbering_table.o $(OUT_LOCAL)/data_dependency_graph.o $(OUT_LOCAL)/graph_analyzer.o $(OUT_LOCAL)/variable_mapping.o

instruction_selector_testd: parserd.o option_parserd.o lexerd.o build_systemd.o dependency_graphd.o symtabd.o heapstackd.o type_systemd.o astd.o cfgd.o basic_blockd.o static_analyzerd.o lexstackd.o instructiond.o heap_queued.o preprocessord.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o lightstackd.o jump_tabled.o optimizerd.o stack_data_aread.o dynamic_stringd.o nesting_stackd.o instruction_selectord.o simulatord.o use_count_trackerd.o instruction_selector_testd.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o local_constantd.o parameter_result_arrayd.o phi_parameter_arrayd.o value_numbering_tabled.o data_dependency_graphd.o graph_analyzerd.o variable_mappingd.o
	$(CC) -o $(OUT_LOCAL)/instruction_selector_testd $(OUT_LOCAL)/parserd.o $(OUT_LOCAL)/option_parserd.o $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/heapstackd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/astd.o $(OUT_LOCAL)/cfgd.o $(OUT_LOCAL)/basic_blockd.o $(OUT_LOCAL)/static_analyzerd.o $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/optimizerd.o $(OUT_LOCAL)/jump_tabled.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/instruction_selectord.o $(OUT_LOCAL)/simulatord.o $(OUT_LOCAL)/use_count_trackerd.o $(OUT_LOCAL)/instruction_selector_testd.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/preprocessord.o $(OUT_LOCAL)/local_constantd.o $(OUT_LOCAL)/parameter_result_arrayd.o $(OUT_LOCAL)/phi_parameter_arrayd.o $(OUT_LOCAL)/value_numbering_tabled.o $(OUT_LOCAL)/data_dependency_graphd.o $(OUT_LOCAL)/graph_analyzerd.o $(OUT_LOCAL)/variable_mappingd.o

oc: compiler.o parser.o option_parser.o lexer.o build_system.o dependency_graph.o symtab.o heapstack.o type_system.o ast.o cfg.o basic_block.o static_analyzer.o lexstack.o instruction.o heap_queue.o preprocessor.o dynamic_array.o hash_set.o dynamic_integer_array.o lightstack.o optimizer.o instruction_selector.o simulator.o use_count_tracker.o jump_table.o stack_data_area.o register_allocator.o instruction_scheduler.o interference_graph.o assembler.o dynamic_string.o nesting_stack.o postprocessor.o data_dependency_graph.o max_priority_queue.o min_priority_queue.o dynamic_set.o ollie_token_array.o local_constant.o parameter_result_array.o phi_parameter_array.o value_numbering_table.o graph_analyzer.o variable_mapping.o
	$(CC) -o $(OUT_LOCAL)/oc $(OUT_LOCAL)/compiler.o $(OUT_LOCAL)/parser.o $(OUT_LOCAL)/option_parser.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/build_system.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/heapstack.o $(OUT_LOCAL)/lexstack.o $(OUT_LOCAL)/symtab.o $(OUT_LOCAL)/type_system.o $(OUT_LOCAL)/ast.o $(OUT_LOCAL)/cfg.o $(OUT_LOCAL)/basic_block.o $(OUT_LOCAL)/static_analyzer.o $(OUT_LOCAL)/instruction.o $(OUT_LOCAL)/heap_queue.o $(OUT_LOCAL)/preprocessor.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/lightstack.o $(OUT_LOCAL)/optimizer.o $(OUT_LOCAL)/instruction_selector.o $(OUT_LOCAL)/simulator.o $(OUT_LOCAL)/use_count_tracker.o $(OUT_LOCAL)/jump_table.o $(OUT_LOCAL)/stack_data_area.o $(OUT_LOCAL)/register_allocator.o $(OUT_LOCAL)/instruction_scheduler.o $(OUT_LOCAL)/interference_graph.o $(OUT_LOCAL)/assembler.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/nesting_stack.o $(OUT_LOCAL)/postprocessor.o $(OUT_LOCAL)/data_dependency_graph.o $(OUT_LOCAL)/max_priority_queue.o $(OUT_LOCAL)/min_priority_queue.o $(OUT_LOCAL)/dynamic_set.o $(OUT_LOCAL)/ollie_token_array.o $(OUT_LOCAL)/local_constant.o $(OUT_LOCAL)/parameter_result_array.o $(OUT_LOCAL)/phi_parameter_array.o $(OUT_LOCAL)/value_numbering_table.o $(OUT_LOCAL)/graph_analyzer.o $(OUT_LOCAL)/variable_mapping.o

oc_debug: compilerd.o parserd.o option_parserd.o lexerd.o build_systemd.o dependency_graphd.o symtabd.o heapstackd.o type_systemd.o astd.o cfgd.o basic_blockd.o static_analyzerd.o lexstackd.o instructiond.o heap_queued.o preprocessord.o dynamic_arrayd.o hash_setd.o dynamic_integer_arrayd.o lightstackd.o optimizerd.o instruction_selectord.o simulatord.o use_count_trackerd.o jump_tabled.o stack_data_aread.o register_allocatord.o instruction_schedulerd.o interference_graphd.o assemblerd.o dynamic_stringd.o nesting_stackd.o postprocessord.o data_dependency_graphd.o max_priority_queued.o min_priority_queued.o dynamic_setd.o ollie_token_arrayd.o local_constantd.o parameter_result_arrayd.o phi_parameter_arrayd.o value_numbering_tabled.o graph_analyzerd.o variable_mappingd.o
	$(CC) -o $(OUT_LOCAL)/ocd $(OUT_LOCAL)/compilerd.o $(OUT_LOCAL)/parserd.o $(OUT_LOCAL)/option_parserd.o $(OUT_LOCAL)/lexerd.o $(OUT_LOCAL)/build_systemd.o $(OUT_LOCAL)/dependency_graphd.o $(OUT_LOCAL)/heapstackd.o $(OUT_LOCAL)/symtabd.o $(OUT_LOCAL)/lexstackd.o $(OUT_LOCAL)/type_systemd.o $(OUT_LOCAL)/astd.o $(OUT_LOCAL)/cfgd.o $(OUT_LOCAL)/basic_blockd.o $(OUT_LOCAL)/static_analyzerd.o $(OUT_LOCAL)/instructiond.o $(OUT_LOCAL)/heap_queued.o $(OUT_LOCAL)/preprocessord.o $(OUT_LOCAL)/dynamic_arrayd.o $(OUT_LOCAL)/hash_setd.o $(OUT_LOCAL)/dynamic_integer_arrayd.o $(OUT_LOCAL)/lightstackd.o $(OUT_LOCAL)/optimizerd.o $(OUT_LOCAL)/instruction_selectord.o $(OUT_LOCAL)/simulatord.o $(OUT_LOCAL)/use_count_trackerd.o $(OUT_LOCAL)/jump_tabled.o $(OUT_LOCAL)/stack_data_aread.o $(OUT_LOCAL)/register_allocatord.o $(OUT_LOCAL)/instruction_schedulerd.o $(OUT_LOCAL)/interference_graphd.o $(OUT_LOCAL)/assemblerd.o $(OUT_LOCAL)/dynamic_stringd.o $(OUT_LOCAL)/nesting_stackd.o $(OUT_LOCAL)/postprocessord.o $(OUT_LOCAL)/data_dependency_graphd.o $(OUT_LOCAL)/max_priority_queued.o $(OUT_LOCAL)/min_priority_queued.o $(OUT_LOCAL)/dynamic_setd.o $(OUT_LOCAL)/ollie_token_arrayd.o $(OUT_LOCAL)/local_constantd.o $(OUT_LOCAL)/parameter_result_arrayd.o $(OUT_LOCAL)/phi_parameter_arrayd.o $(OUT_LOCAL)/value_numbering_tabled.o $(OUT_LOCAL)/graph_analyzerd.o $(OUT_LOCAL)/variable_mappingd.o

memory_checker: memory_checker.o dynamic_array.o hash_set.o dynamic_integer_array.o
	$(CC) -pthread -o $(OUT_LOCAL)/memory_checker $(OUT_LOCAL)/memory_checker.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o

ollie_run_validator: ollie_run_validator.o dynamic_array.o hash_set.o dynamic_integer_array.o lexer.o dependency_graph.o dynamic_string.o ollie_token_array.o
	$(CC) -pthread -o $(OUT_LOCAL)/ollie_run_validator $(OUT_LOCAL)/ollie_run_validator.o $(OUT_LOCAL)/dynamic_array.o $(OUT_LOCAL)/hash_set.o $(OUT_LOCAL)/dynamic_integer_array.o $(OUT_LOCAL)/lexer.o $(OUT_LOCAL)/dependency_graph.o $(OUT_LOCAL)/dynamic_string.o $(OUT_LOCAL)/ollie_token_array.o

stest: symtab_test
	$(OUT_LOCAL)/symtab_test

stestd: symtab_testd
	$(OUT_LOCAL)/symtab_testd

hash_test: hash_set_test
	$(OUT_LOCAL)/hash_set_test

test_data_area: stack_data_area_test
	$(OUT_LOCAL)/stack_data_area_test -f ./oc/test_files/data_area_test_input.ol

ptest: parser_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/parser_test -i -d -f
	
ptest-debug: parser_test_debug
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/parser_test_debug -i -d -f

test_priority_queues: priority_queue_test
	$(OUT_LOCAL)/priority_queue_test

front_test: front_end_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/front_end_test -i -t -d -f

# No timed output
front_test_non_timed: front_end_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/front_end_test -i -d -f

middle_test: middle_end_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/middle_end_test -i -d -t -f

middle_test_non_timed: middle_end_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/middle_end_test -i -d -f

selector_test: instruction_selector_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/instruction_selector_test -i -d -t -f 

selector_test_non_timed: instruction_selector_test
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_LOCAL)/instruction_selector_test -i -d -f

string_test: dynamic_string_test
	$(OUT_LOCAL)/dynamic_string_test

string_test_debug: dynamic_string_testd
	$(OUT_LOCAL)/dynamic_string_testd

compiler_test: oc
	@for input in $(inputs); do \
		output=$$(echo $$input | sed 's|^$(SINGLE_FILE_TEST_DIRECTORY)|$(OUTPUTTED_ASSEMBLY_DIR)|' | sed 's|\.ol$$|.s|'); \
		echo "Running ./oc/out/oc -ditsa -f $$input -o $$output"; \
		./oc/out/oc -ditsa -f $$input -o $$output; \
	done

# This is for our comparisons - a non-timed test
compiler_test_non_timed: oc
	@for input in $(inputs); do \
		output=$$(echo $$input | sed 's|^$(SINGLE_FILE_TEST_DIRECTORY)|$(OUTPUTTED_ASSEMBLY_DIR)|' | sed 's|\.ol$$|.s|'); \
		echo "Running ./oc/out/oc -disa -f $$input -o $$output"; \
		./oc/out/oc -disa -f $$input -o $$output; \
	done

# This test is both non-timed *and* only prints out register allocations
compiler_test_allocation_only: oc
	@for input in $(inputs); do \
		output=$$(echo $$input | sed 's|^$(SINGLE_FILE_TEST_DIRECTORY)|$(OUTPUTTED_ASSEMBLY_DIR)|' | sed 's|\.ol$$|.s|'); \
		echo "Running ./oc/out/oc -sra -f $$input -o $$output"; \
		./oc/out/oc -sra -f $$input -o $$output; \
	done

# This one will run a trace by outputting the status code at the end
trace_compiler_test_allocation_only: oc
	@for input in $(inputs); do \
		output=$$(echo $$input | sed 's|^$(SINGLE_FILE_TEST_DIRECTORY)|$(OUTPUTTED_ASSEMBLY_DIR)|' | sed 's|\.ol$$|.s|'); \
		echo "Running ./oc/out/oc -sra -f $$input -o $$output"; \
		./oc/out/oc -sra -f $$input -o $$output; \
		status=$$?;\
		echo "Returned a code of: $$status"; \
	done

# A performance test will skip printing out any extra debug info and just time the compiler to see how our
# performance does. Printing is costly and slow, which is why we turn most of it off here as to not skew
# the results
performance_test: oc
	@for input in $(inputs); do \
		output=$$(echo $$input | sed 's|^$(SINGLE_FILE_TEST_DIRECTORY)|$(OUTPUTTED_ASSEMBLY_DIR)|' | sed 's|\.ol$$|.s|'); \
		echo "Running ./oc/out/oc -ts -f $$input -o $$output"; \
		./oc/out/oc -tms -f $$input -o $$output; \
	done

# A memory check run will use valgrind and run a C test that checks each file individually for memory errors
# This can be slow but it runs as part of CI
memory_check: oc_debug memory_checker
	$(OUT_LOCAL)/memory_checker 24 $(SINGLE_FILE_TEST_DIRECTORY) $(MULTI_FILE_TEST_DIRECTORY) $(OUT_LOCAL)

# Ollie run validator checks the output of programs that expect a specific output. For more details
# please see the top comment in the source code itself
ollie_run_validation: oc ollie_run_validator
	$(OUT_LOCAL)/ollie_run_validator 24 $(SINGLE_FILE_TEST_DIRECTORY) $(MULTI_FILE_TEST_DIRECTORY) $(OUT_LOCAL)

array_test: dynamic_array_test
	$(OUT_LOCAL)/dynamic_array_test

set_test: dynamic_set_test
	$(OUT_LOCAL)/dynamic_set_test

interference_graph_test: interference_graph_tester
	$(OUT_LOCAL)/interference_graph_test

######################################################################## CI VERSIONS #############################################################################

ltest-CI: lexer_test-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/lexer_test

lexer_test-CI: lexer-CI.o lexer_test-CI.o lexstack-CI.o dynamic_string-CI.o ollie_token_array-CI.o
	$(CC) -o $(OUT_CI)/lexer_test $(OUT_CI)/lexer_test.o $(OUT_CI)/lexer.o $(OUT_CI)/lexstack.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/ollie_token_array.o

lexer_test-CI.o: $(TEST_SUITE_PATH)/lexer_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/lexer_test.c -o $(OUT_CI)/lexer_test.o

hash_set_test-CI.o: &(TEST_SUITE_PATH)/hash_set_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/hash_set_test.c -o $(OUT_CI)/hash_set_test.o

lexer-CI.o: $(LEX_PATH)/lexer.c
	$(CC) $(CFLAGS) $(LEX_PATH)/lexer.c -o $(OUT_CI)/lexer.o

lexer-CId.o: $(LEX_PATH)/lexer.c
	$(CC) $(CFLAGS) -g $(LEX_PATH)/lexer.c -o $(OUT_CI)/lexerd.o

build_system-CI.o: $(BUILD_SYSTEM_PATH)/build_system.c
	$(CC) $(CFLAGS) $(BUILD_SYSTEM_PATH)/build_system.c -o $(OUT_CI)/build_system.o

build_system-CId.o: $(BUILD_SYSTEM_PATH)/build_system.c
	$(CC) -g $(CFLAGS) $(BUILD_SYSTEM_PATH)/build_system.c -o $(OUT_CI)/build_systemd.o

dependency_graph-CI.o: $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c
	$(CC) $(CFLAGS) $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c -o $(OUT_CI)/dependency_graph.o

dependency_graph-CId.o: $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c
	$(CC) $(CFLAGS) -g $(DEPENDENCY_GRAPH_PATH)/dependency_graph.c -o $(OUT_CI)/dependency_graphd.o

graph_analyzer-CI.o: $(GRAPH_ANALYZER_PATH)/graph_analyzer.c
	$(CC) $(CFLAGS) $(GRAPH_ANALYZER_PATH)/graph_analyzer.c -o $(OUT_CI)/graph_analyzer.o

graph_analyzer-CId.o: $(GRAPH_ANALYZER_PATH)/graph_analyzer.c
	$(CC) $(CFLAGS) -g $(GRAPH_ANALYZER_PATH)/graph_analyzer.c -o $(OUT_CI)/graph_analyzerd.o

heapstack-CI.o: $(STACK_PATH)/heapstack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/heapstack.c -o $(OUT_CI)/heapstack.o

heapstack-CId.o: $(STACK_PATH)/heapstack.c
	$(CC) $(CFLAGS) -g $(STACK_PATH)/heapstack.c -o $(OUT_CI)/heapstackd.o

heap_queue-CI.o: $(QUEUE_PATH)/heap_queue.c
	$(CC) $(CFLAGS) $(QUEUE_PATH)/heap_queue.c -o $(OUT_CI)/heap_queue.o

heap_queue-CId.o: $(QUEUE_PATH)/heap_queue.c
	$(CC) $(CFLAGS) -g $(QUEUE_PATH)/heap_queue.c -o $(OUT_CI)/heap_queued.o

min_priority_queue-CI.o: $(QUEUE_PATH)/min_priority_queue.c
	$(CC) $(CFLAGS) $(QUEUE_PATH)/min_priority_queue.c -o $(OUT_CI)/min_priority_queue.o

min_priority_queue-CId.o: $(QUEUE_PATH)/min_priority_queue.c
	$(CC) $(CFLAGS) -g $(QUEUE_PATH)/min_priority_queue.c -o $(OUT_CI)/min_priority_queued.o

max_priority_queue-CI.o: $(QUEUE_PATH)/max_priority_queue.c
	$(CC) $(CFLAGS) $(QUEUE_PATH)/max_priority_queue.c -o $(OUT_CI)/max_priority_queue.o

max_priority_queue-CId.o: $(QUEUE_PATH)/max_priority_queue.c
	$(CC) $(CFLAGS) -g $(QUEUE_PATH)/max_priority_queue.c -o $(OUT_CI)/max_priority_queued.o

dynamic_array-CI.o: $(DYNAMIC_ARRAY_PATH)/dynamic_array.c
	$(CC) $(CFLAGS) $(DYNAMIC_ARRAY_PATH)/dynamic_array.c -o $(OUT_CI)/dynamic_array.o

dynamic_array-CId.o: $(DYNAMIC_ARRAY_PATH)/dynamic_array.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_ARRAY_PATH)/dynamic_array.c -o $(OUT_CI)/dynamic_arrayd.o

dynamic_integer_array-CI.o: $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c
	$(CC) $(CFLAGS) $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c -o $(OUT_CI)/dynamic_integer_array.o

dynamic_integer_array-CId.o: $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_INTEGER_ARRAY_PATH)/dynamic_integer_array.c -o $(OUT_CI)/dynamic_integer_arrayd.o

parameter_result_array-CI.o: $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c
	$(CC) $(CFLAGS) $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c -o $(OUT_CI)/parameter_result_array.o

parameter_result_array-CId.o: $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c
	$(CC) $(CFLAGS) -g $(PARAMETER_RESULT_ARRAY_PATH)/parameter_result_array.c -o $(OUT_CI)/parameter_result_arrayd.o

phi_parameter_array-CI.o: $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c
	$(CC) $(CFLAGS) $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c -o $(OUT_CI)/phi_parameter_array.o

phi_parameter_array-CId.o: $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c
	$(CC) $(CFLAGS) -g $(PHI_PARAMETER_ARRAY_PATH)/phi_parameter_array.c -o $(OUT_CI)/phi_parameter_arrayd.o

ollie_token_array-CI.o: $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c
	$(CC) $(CFLAGS) $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c -o $(OUT_CI)/ollie_token_array.o

ollie_token_array-CId.o: $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c
	$(CC) $(CFLAGS) -g $(OLLIE_TOKEN_ARRAY_PATH)/ollie_token_array.c -o $(OUT_CI)/ollie_token_arrayd.o

dynamic_set-CI.o: $(DYNAMIC_SET_PATH)/dynamic_set.c
	$(CC) $(CFLAGS) $(DYNAMIC_SET_PATH)/dynamic_set.c -o $(OUT_CI)/dynamic_set.o

dynamic_set-CId.o: $(DYNAMIC_SET_PATH)/dynamic_set.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_SET_PATH)/dynamic_set.c -o $(OUT_CI)/dynamic_setd.o

hash_set-CI.o: $(HASH_SET_PATH)/hash_set.c
	$(CC) $(CFLAGS) $(HASH_SET_PATH)/hash_set.c -o $(OUT_CI)/hash_set.o

hash_set-CId.o: $(HASH_SET_PATH)/hash_set.c
	$(CC) $(CFLAGS) -g $(HASH_SET_PATH)/hash_set.c -o $(OUT_CI)/hash_setd.o
	
value_numbering_table-CI.o: $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c
	$(CC) $(CFLAGS) $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c -o $(OUT_CI)/value_numbering_table.o

value_numbering_table-CId.o: $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c
	$(CC) $(CFLAGS) -g $(VALUE_NUMBERING_TABLE_PATH)/value_numbering_table.c -o $(OUT_CI)/value_numbering_tabled.o

variable_mapping-CI.o: $(VARIABLE_MAPPING_PATH)/variable_mapping.c
	$(CC) $(CFLAGS) $(VARIABLE_MAPPING_PATH)/variable_mapping.c -o $(OUT_CI)/variable_mapping.o

variable_mapping-CId.o: $(VARIABLE_MAPPING_PATH)/variable_mapping.c
	$(CC) $(CFLAGS) -g $(VARIABLE_MAPPING_PATH)/variable_mapping.c -o $(OUT_CI)/variable_mappingd.o

dynamic_string-CI.o: $(DYNAMIC_STRING_PATH)/dynamic_string.c
	$(CC) $(CFLAGS) $(DYNAMIC_STRING_PATH)/dynamic_string.c -o $(OUT_CI)/dynamic_string.o

dynamic_string-CId.o: $(DYNAMIC_STRING_PATH)/dynamic_string.c
	$(CC) $(CFLAGS) -g $(DYNAMIC_STRING_PATH)/dynamic_string.c -o $(OUT_CI)/dynamic_stringd.o

lexstack-CI.o: $(STACK_PATH)/lexstack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/lexstack.c -o $(OUT_CI)/lexstack.o

lexstack-CId.o: $(STACK_PATH)/lexstack.c
	$(CC) $(CFLAGS) -g $(STACK_PATH)/lexstack.c -o $(OUT_CI)/lexstackd.o

lightstack-CI.o: $(STACK_PATH)/lightstack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/lightstack.c -o $(OUT_CI)/lightstack.o

lightstack-CId.o: $(STACK_PATH)/lightstack.c
	$(CC) $(CFLAGS) -g $(STACK_PATH)/lightstack.c -o $(OUT_CI)/lightstackd.o

nesting_stack-CI.o: $(STACK_PATH)/nesting_stack.c
	$(CC) $(CFLAGS) $(STACK_PATH)/nesting_stack.c -o $(OUT_CI)/nesting_stack.o

nesting_stack-CId.o: $(STACK_PATH)/nesting_stack.c
	$(CC) $(CFLAGS) -g $(STACK_PATH)/nesting_stack.c -o $(OUT_CI)/nesting_stackd.o

ast-CI.o: $(AST_PATH)/ast.c
	$(CC) $(CFLAGS) $(AST_PATH)/ast.c -o $(OUT_CI)/ast.o

ast-CId.o: $(AST_PATH)/ast.c
	$(CC) $(CFLAGS) -g $(AST_PATH)/ast.c -o $(OUT_CI)/astd.o

local_constant-CI.o: $(LOCAL_CONSTANT_PATH)/local_constant.c
	$(CC) $(CFLAGS) $(LOCAL_CONSTANT_PATH)/local_constant.c -o $(OUT_CI)/local_constant.o

local_constant-CId.o: $(LOCAL_CONSTANT_PATH)/local_constant.c
	$(CC) $(CFLAGS) -g $(LOCAL_CONSTANT_PATH)/local_constant.c -o $(OUT_CI)/local_constantd.o

preprocessor-CI.o: $(PREPROC_PATH)/preprocessor.c
	$(CC) $(CFLAGS) $(PREPROC_PATH)/preprocessor.c -o $(OUT_CI)/preprocessor.o

preprocessor-CId.o: $(PREPROC_PATH)/preprocessor.c
	$(CC) $(CFLAGS) -g $(PREPROC_PATH)/preprocessor.c -o $(OUT_CI)/preprocessord.o

stack_data_area-CI.o: $(STACK_DATA_AREA_PATH)/stack_data_area.c
	$(CC) $(CFLAGS) $(STACK_DATA_AREA_PATH)/stack_data_area.c -o $(OUT_CI)/stack_data_area.o

stack_data_area-CId.o: $(STACK_DATA_AREA_PATH)/stack_data_area.c
	$(CC) $(CFLAGS) -g $(STACK_DATA_AREA_PATH)/stack_data_area.c -o $(OUT_CI)/stack_data_aread.o

stack_data_area_test-CI.o: $(TEST_SUITE_PATH)/stack_data_area_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/stack_data_area_test.c -o $(OUT_CI)/stack_data_area_test.o

interference_graph_test-CI.o: $(TEST_SUITE_PATH)/interference_graph_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/interference_graph_test.c -o $(OUT_CI)/interference_graph_test.o

symtab-CI.o: $(SYMTAB_PATH)/symtab.c
	$(CC) $(CFLAGS) $(SYMTAB_PATH)/symtab.c -o $(OUT_CI)/symtab.o

symtab-CId.o: $(SYMTAB_PATH)/symtab.c
	$(CC) $(CFLAGS) -g $(SYMTAB_PATH)/symtab.c -o $(OUT_CI)/symtabd.o

jump_table-CI.o: $(JUMP_TABLE_PATH)/jump_table.c
	$(CC) $(CFLAGS) $(JUMP_TABLE_PATH)/jump_table.c -o $(OUT_CI)/jump_table.o

jump_table-CId.o: $(JUMP_TABLE_PATH)/jump_table.c
	$(CC) $(CFLAGS) -g $(JUMP_TABLE_PATH)/jump_table.c -o $(OUT_CI)/jump_tabled.o

cfg-CI.o: $(CFG_PATH)/cfg.c
	$(CC) $(CFLAGS) $(CFG_PATH)/cfg.c -o $(OUT_CI)/cfg.o

cfg-CId.o: $(CFG_PATH)/cfg.c
	$(CC) $(CFLAGS) -g $(CFG_PATH)/cfg.c -o $(OUT_CI)/cfgd.o

simulator-CI.o: $(SIMULATOR_PATH)/simulator.c
	$(CC) $(CFLAGS) $(SIMULATOR_PATH)/simulator.c -o $(OUT_CI)/simulator.o

simulator-CId.o: $(SIMULATOR_PATH)/simulator.c
	$(CC) -g $(CFLAGS) $(SIMULATOR_PATH)/simulator.c -o $(OUT_CI)/simulatord.o

basic_block-CI.o: $(BASIC_BLOCK_PATH)/basic_block.c
	$(CC) $(CFLAGS) $(BASIC_BLOCK_PATH)/basic_block.c -o $(OUT_CI)/basic_block.o

basic_block-CId.o: $(BASIC_BLOCK_PATH)/basic_block.c
	$(CC) $(CFLAGS) -g $(BASIC_BLOCK_PATH)/basic_block.c -o $(OUT_CI)/basic_blockd.o

static_analyzer-CI.o: $(STATIC_ANALYZER_PATH)/static_analyzer.c
	$(CC) $(CFLAGS) $(STATIC_ANALYZER_PATH)/static_analyzer.c -o $(OUT_CI)/static_analyzer.o

static_analyzer-CId.o: $(STATIC_ANALYZER_PATH)/static_analyzer.c
	$(CC) $(CFLAGS) -g $(STATIC_ANALYZER_PATH)/static_analyzer.c -o $(OUT_CI)/static_analyzerd.o

optimizer-CI.o: $(OPTIMIZER_PATH)/optimizer.c
	$(CC) $(CFLAGS) $(OPTIMIZER_PATH)/optimizer.c -o $(OUT_CI)/optimizer.o

optimizer-CId.o: $(OPTIMIZER_PATH)/optimizer.c
	$(CC) $(CFLAGS) -g $(OPTIMIZER_PATH)/optimizer.c -o $(OUT_CI)/optimizerd.o

instruction_selector-CI.o: $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c
	$(CC) $(CFLAGS) $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c -o $(OUT_CI)/instruction_selector.o

instruction_selector-CId.o: $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c
	$(CC) $(CFLAGS) -g $(INSTRUCTION_SELECTOR_PATH)/instruction_selector.c -o $(OUT_CI)/instruction_selectord.o

use_count_tracker-CI.o: $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c
	$(CC) $(CFLAGS) $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c -o $(OUT_CI)/use_count_tracker.o

use_count_tracker-CId.o: $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c
	$(CC) $(CFLAGS) -g $(USE_COUNT_TRACKER_PATH)/use_count_tracker.c -o $(OUT_CI)/use_count_trackerd.o

instruction_scheduler-CI.o: $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c
	$(CC) $(CFLAGS) $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c -o $(OUT_CI)/instruction_scheduler.o

instruction_scheduler-CId.o: $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c
	$(CC) $(CFLAGS) -g $(INSTRUCTION_SCHEDULER_PATH)/instruction_scheduler.c -o $(OUT_CI)/instruction_schedulerd.o

register_allocator-CI.o: $(REGISTER_ALLOCATOR_PATH)/register_allocator.c
	$(CC) $(CFLAGS) $(REGISTER_ALLOCATOR_PATH)/register_allocator.c -o $(OUT_CI)/register_allocator.o

register_allocator-CId.o: $(REGISTER_ALLOCATOR_PATH)/register_allocator.c
	$(CC) $(CFLAGS) -g $(REGISTER_ALLOCATOR_PATH)/register_allocator.c -o $(OUT_CI)/register_allocatord.o

assembler-CI.o: $(ASSEMBLER_PATH)/assembler.c
	$(CC) $(CFLAGS) $(ASSEMBLER_PATH)/assembler.c -o $(OUT_CI)/assembler-CI.o

assembler-CId.o: $(ASSEMBLER_PATH)/assembler.c
	$(CC) $(CFLAGS) -g $(ASSEMBLER_PATH)/assembler.c -o $(OUT_CI)/assembler-CId.o

interference_graph-CI.o: $(INTERFERENCE_GRAPH_PATH)/interference_graph.c
	$(CC) $(CFLAGS) $(INTERFERENCE_GRAPH_PATH)/interference_graph.c -o $(OUT_CI)/interference_graph.o

interference_graph-CId.o: $(INTERFERENCE_GRAPH_PATH)/interference_graph.c
	$(CC) $(CFLAGS) -g $(INTERFERENCE_GRAPH_PATH)/interference_graph.c -o $(OUT_CI)/interference_graphd.o

type_system-CI.o: $(TYPE_SYSTEM_PATH)/type_system.c
	$(CC) $(CFLAGS) $(TYPE_SYSTEM_PATH)/type_system.c -o $(OUT_CI)/type_system.o

type_system-CId.o: $(TYPE_SYSTEM_PATH)/type_system.c
	$(CC) $(CFLAGS) -g $(TYPE_SYSTEM_PATH)/type_system.c -o $(OUT_CI)/type_systemd.o

postprocessor-CI.o: $(POSTPROCESSOR_PATH)/postprocessor.c
	$(CC) $(CFLAGS) $(POSTPROCESSOR_PATH)/postprocessor.c -o $(OUT_CI)/postprocessor.o

postprocessor-CId.o: $(POSTPROCESSOR_PATH)/postprocessor.c
	$(CC) $(CFLAGS) -g $(POSTPROCESSOR_PATH)/postprocessor.c -o $(OUT_CI)/postprocessord.o

parser-CI.o: $(PARSER_PATH)/parser.c
	$(CC) $(CFLAGS) $(PARSER_PATH)/parser.c -o $(OUT_CI)/parser.o

parser-CId.o: $(PARSER_PATH)/parser.c
	$(CC) $(CFLAGS) -g $(PARSER_PATH)/parser.c -o $(OUT_CI)/parserd.o

option_parser-CI.o: $(OPTION_PARSER_PATH)/option_parser.c
	$(CC) $(CFLAGS) $(OPTION_PARSER_PATH)/option_parser.c -o $(OUT_CI)/option_parser.o

option_parser-CId.o: $(OPTION_PARSER_PATH)/option_parser.c
	$(CC) -g $(CFLAGS) $(OPTION_PARSER_PATH)/option_parser.c -o $(OUT_CI)/option_parserd.o

compiler-CI.o: ./oc/compiler/compiler.c 
	$(CC) $(CFLAGS) ./oc/compiler/compiler.c -o $(OUT_CI)/compiler.o

compiler-CId.o: ./oc/compiler/compiler.c 
	$(CC) $(CFLAGS) -g ./oc/compiler/compiler.c -o $(OUT_CI)/compilerd.o

data_dependency_graph-CI.o : $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c
	$(CC) $(CFLAGS) $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c -o $(OUT_CI)/data_dependency_graph.o

data_dependency_graph-CId.o : $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c
	$(CC) $(CFLAGS) -g $(DATA_DEPENDENCY_GRAPH_PATH)/data_dependency_graph.c -o $(OUT_CI)/data_dependency_graphd.o

instruction-CI.o: $(INSTRUCTION_PATH)/instruction.c
	$(CC) $(CFLAGS) $(INSTRUCTION_PATH)/instruction.c -o $(OUT_CI)/instruction.o 

instruction-CId.o: $(INSTRUCTION_PATH)/instruction.c
	$(CC) $(CFLAGS) -g $(INSTRUCTION_PATH)/instruction.c -o $(OUT_CI)/instructiond.o 

symtab_test-CI.o: $(TEST_SUITE_PATH)/symtab_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/symtab_test.c -o $(OUT_CI)/symtab_test.o

dynamic_array_test-CI.o: $(TEST_SUITE_PATH)/dynamic_array_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/dynamic_array_test.c -o $(OUT_CI)/dynamic_array_test.o

dynamic_set_test-CI.o: $(TEST_SUITE_PATH)/dynamic_set_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/dynamic_set_test.c -o $(OUT_CI)/dynamic_set_test.o

priority_queue_test-CI.o: $(TEST_SUITE_PATH)/priority_queue_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/priority_queue_test.c -o $(OUT_CI)/priority_queue_test.o

dynamic_string_test-CI.o: $(TEST_SUITE_PATH)/dynamic_string_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/dynamic_string_test.c -o $(OUT_CI)/dynamic_string_test.o

dynamic_string_test-CI: dynamic_string_test-CI.o dynamic_string-CI.o
	$(CC) -o $(OUT_CI)/dynamic_string_test $(OUT_CI)/dynamic_string_test.o $(OUT_CI)/dynamic_string.o

dynamic_array_test-CI: dynamic_array_test-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o
	$(CC) -o $(OUT_CI)/dynamic_array_test $(OUT_CI)/dynamic_array_test.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o

dynamic_set_test-CI: dynamic_set_test-CI.o dynamic_set-CI.o
	$(CC) -o $(OUT_CI)/dynamic_set_test $(OUT_CI)/dynamic_set_test.o $(OUT_CI)/dynamic_set.o

parser_test-CI.o: $(TEST_SUITE_PATH)/parser_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/parser_test.c -o $(OUT_CI)/parser_test.o

parser_test-CI: parser-CI.o option_parser-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o parser_test-CI.o symtab-CI.o lexstack-CI.o heapstack-CI.o type_system-CI.o ast-CI.o heap_queue-CI.o lightstack-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o stack_data_area-CI.o instruction-CI.o dynamic_string-CI.o nesting_stack-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o preprocessor-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o
	$(CC) -o $(OUT_CI)/parser_test $(OUT_CI)/parser_test.o $(OUT_CI)/parser.o $(OUT_CI)/option_parser.o $(OUT_CI)/lexstack.o $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/heapstack.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/ast.o $(OUT_CI)/heap_queue.o $(OUT_CI)/lightstack.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/instruction.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/preprocessor.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o

symtab_test-CI: symtab-CI.o symtab_test-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o type_system-CI.o lexstack-CI.o lightstack-CI.o stack_data_area-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o heap_queue-CI.o heapstack-CI.o dynamic_string-CI.o nesting_stack-CI.o jump_table-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o
	$(CC) -o $(OUT_CI)/symtab_test $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/symtab_test.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/lexstack.o $(OUT_CI)/lightstack.o $(OUT_CI)/stack_data_area.o  $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/heap_queue.o $(OUT_CI)/heapstack.o $(OUT_CI)/jump_table.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o

hash_set_test-CI: hash_set_test-CI.o symtab-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o type_system-CI.o lexstack-CI.o lightstack-CI.o stack_data_area-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o heap_queue-CI.o heapstack-CI.o jump_table-CI.o dynamic_string-CI.o nesting_stack-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o basic_block-CI.o instruction-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o
	$(CC) -o $(OUT_CI)/hash_set_test $(OUT_CI)/hash_set_test.o $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/lexstack.o $(OUT_CI)/lightstack.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/heap_queue.o $(OUT_CI)/heapstack.o $(OUT_CI)/jump_table.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/basic_block.o $(OUT_CI)/instruction.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o

stack_data_area_test-CI: stack_data_area_test-CI.o type_system-CI.o lexstack-CI.o lightstack-CI.o symtab-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o instruction-CI.o stack_data_area-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o ast-CI.o cfg-CI.o basic_block-CI.o variable_mapping-CI.o static_analyzer-CI.o parser-CI.o option_parser-CI.o heap_queue-CI.o heapstack-CI.o jump_table-CI.o dynamic_string-CI.o nesting_stack-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o preprocessor-CI.o local_constant-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o graph_analyzer-CI.o
	$(CC) -o $(OUT_CI)/stack_data_area_test $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/stack_data_area_test.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/lexstack.o $(OUT_CI)/lightstack.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/instruction.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/ast.o $(OUT_CI)/cfg.o $(OUT_CI)/basic_block.o $(OUT_CI)/variable_mapping.o $(OUT_CI)/static_analyzer.o $(OUT_CI)/parser.o $(OUT_CI)/option_parser.o $(OUT_CI)/heap_queue.o $(OUT_CI)/heapstack.o $(OUT_CI)/jump_table.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/preprocessor.o $(OUT_CI)/local_constant.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o $(OUT_CI)/graph_analyzer.o
	
front_end_test-CI.o: $(TEST_SUITE_PATH)/front_end_test.c
	$(CC) $(CFLAGS) -o $(OUT_CI)/front_end_test.o $(TEST_SUITE_PATH)/front_end_test.c

middle_end_test-CI.o: $(TEST_SUITE_PATH)/middle_end_test.c
	$(CC) $(CFLAGS) -o $(OUT_CI)/middle_end_test.o $(TEST_SUITE_PATH)/middle_end_test.c

instruction_selector_test-CI.o: $(TEST_SUITE_PATH)/instruction_selector_test.c
	$(CC) $(CFLAGS) -o $(OUT_CI)/instruction_selector_test.o $(TEST_SUITE_PATH)/instruction_selector_test.c

memory_checker-CI.o: $(TEST_SUITE_PATH)/memory_test.c
	$(CC) $(CFLAGS) -pthread -o $(OUT_CI)/memory_checker.o $(TEST_SUITE_PATH)/memory_test.c

ollie_run_validator-CI.o: $(TEST_SUITE_PATH)/ollie_run_validator.c
	$(CC) $(CFLAGS) -pthread -o $(OUT_CI)/ollie_run_validator.o $(TEST_SUITE_PATH)/ollie_run_validator.c

preprocessor_test-CI: preprocessor_test-CI.o preprocessor-CI.o symtab-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o type_system-CI.o lexstack-CI.o lightstack-CI.o stack_data_area-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o heap_queue-CI.o heapstack-CI.o jump_table-CI.o dynamic_string-CI.o nesting_stack-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o option_parser-CI.o
	$(CC) -o $(OUT_CI)/preprocessor_test $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/preprocessor_test.o $(OUT_CI)/preprocessor.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/lexstack.o $(OUT_CI)/lightstack.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/heap_queue.o $(OUT_CI)/heapstack.o $(OUT_CI)/jump_table.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/option_parser.o

preprocessor_test-CI.o: $(TEST_SUITE_PATH)/preprocessor_test.c
	$(CC) $(CFLAGS) $(TEST_SUITE_PATH)/preprocessor_test.c -o $(OUT_CI)/preprocessor_test.o

interference_graph_tester-CI: parser-CI.o option_parser-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o symtab-CI.o heapstack-CI.o type_system-CI.o ast-CI.o cfg-CI.o basic_block-CI.o static_analyzer-CI.o lexstack-CI.o instruction-CI.o heap_queue-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o lightstack-CI.o optimizer-CI.o instruction_selector-CI.o simulator-CI.o use_count_tracker-CI.o jump_table-CI.o stack_data_area-CI.o interference_graph-CI.o interference_graph_test-CI.o dynamic_string-CI.o nesting_stack-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o local_constant-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o value_numbering_table-CI.o graph_analyzer-CI.o variable_mapping-CI.o
	$(CC) -o $(OUT_CI)/interference_graph_test $(OUT_CI)/interference_graph_test.o $(OUT_CI)/parser.o $(OUT_CI)/option_parser.o $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/heapstack.o $(OUT_CI)/lexstack.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/ast.o $(OUT_CI)/cfg.o $(OUT_CI)/basic_block.o $(OUT_CI)/static_analyzer.o $(OUT_CI)/instruction.o $(OUT_CI)/heap_queue.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/lightstack.o $(OUT_CI)/optimizer.o $(OUT_CI)/instruction_selector.o $(OUT_CI)/simulator.o $(OUT_CI)/use_count_tracker.o $(OUT_CI)/jump_table.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/interference_graph.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/local_constant.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o $(OUT_CI)/value_numbering_table.o $(OUT_CI)/graph_analyzer.o $(OUT_CI)/variable_mapping.o

front_end_test-CI: front_end_test-CI.o parser-CI.o option_parser-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o symtab-CI.o heapstack-CI.o type_system-CI.o ast-CI.o cfg-CI.o basic_block-CI.o variable_mapping-CI.o static_analyzer-CI.o lexstack-CI.o instruction-CI.o heap_queue-CI.o preprocessor-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o lightstack-CI.o jump_table-CI.o stack_data_area-CI.o dynamic_string-CI.o nesting_stack-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o local_constant-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o graph_analyzer-CI.o
	$(CC) -o $(OUT_CI)/front_end_test $(OUT_CI)/front_end_test.o $(OUT_CI)/parser.o $(OUT_CI)/option_parser.o $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/heapstack.o $(OUT_CI)/lexstack.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/ast.o $(OUT_CI)/cfg.o $(OUT_CI)/basic_block.o $(OUT_CI)/variable_mapping.o $(OUT_CI)/static_analyzer.o $(OUT_CI)/instruction.o $(OUT_CI)/heap_queue.o $(OUT_CI)/preprocessor.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/lightstack.o $(OUT_CI)/jump_table.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/local_constant.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o $(OUT_CI)/graph_analyzer.o

middle_end_test-CI: middle_end_test-CI.o parser-CI.o option_parser-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o symtab-CI.o heapstack-CI.o type_system-CI.o ast-CI.o cfg-CI.o basic_block-CI.o variable_mapping-CI.o static_analyzer-CI.o lexstack-CI.o instruction-CI.o heap_queue-CI.o preprocessor-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o lightstack-CI.o jump_table-CI.o optimizer-CI.o stack_data_area-CI.o dynamic_string-CI.o nesting_stack-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o local_constant-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o value_numbering_table-CI.o data_dependency_graph-CI.o graph_analyzer-CI.o
	$(CC) -o $(OUT_CI)/middle_end_test $(OUT_CI)/middle_end_test.o $(OUT_CI)/parser.o $(OUT_CI)/option_parser.o $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/heapstack.o $(OUT_CI)/lexstack.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/ast.o $(OUT_CI)/cfg.o $(OUT_CI)/basic_block.o $(OUT_CI)/variable_mapping.o $(OUT_CI)/static_analyzer.o $(OUT_CI)/instruction.o $(OUT_CI)/heap_queue.o $(OUT_CI)/preprocessor.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/lightstack.o $(OUT_CI)/optimizer.o $(OUT_CI)/jump_table.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/local_constant.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o $(OUT_CI)/value_numbering_table.o $(OUT_CI)/data_dependency_graph.o $(OUT_CI)/graph_analyzer.o

instruction_selector_test-CI: parser-CI.o option_parser-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o symtab-CI.o heapstack-CI.o type_system-CI.o ast-CI.o cfg-CI.o basic_block-CI.o static_analyzer-CI.o lexstack-CI.o instruction-CI.o heap_queue-CI.o preprocessor-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o lightstack-CI.o jump_table-CI.o optimizer-CI.o stack_data_area-CI.o dynamic_string-CI.o nesting_stack-CI.o instruction_selector-CI.o simulator-CI.o use_count_tracker-CI.o instruction_selector_test-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o local_constant-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o value_numbering_table-CI.o data_dependency_graph-CI.o graph_analyzer-CI.o variable_mapping-CI.o
	$(CC) -o $(OUT_CI)/instruction_selector_test $(OUT_CI)/parser.o $(OUT_CI)/option_parser.o $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/heapstack.o $(OUT_CI)/lexstack.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/ast.o $(OUT_CI)/cfg.o $(OUT_CI)/basic_block.o $(OUT_CI)/static_analyzer.o $(OUT_CI)/instruction.o $(OUT_CI)/heap_queue.o $(OUT_CI)/preprocessor.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/lightstack.o $(OUT_CI)/optimizer.o $(OUT_CI)/jump_table.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/instruction_selector.o $(OUT_CI)/simulator.o $(OUT_CI)/use_count_tracker.o $(OUT_CI)/instruction_selector_test.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/local_constant.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o $(OUT_CI)/value_numbering_table.o $(OUT_CI)/data_dependency_graph.o $(OUT_CI)/graph_analyzer.o $(OUT_CI)/variable_mapping.o

memory_checker-CI: memory_checker-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o
	$(CC) -pthread -o $(OUT_CI)/memory_checker $(OUT_CI)/memory_checker.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o

ollie_run_validator-CI: ollie_run_validator-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o lexer-CI.o dependency_graph-CI.o dynamic_string-CI.o ollie_token_array-CI.o
		$(CC) -pthread -o $(OUT_CI)/ollie_run_validator $(OUT_CI)/ollie_run_validator.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/lexer.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/ollie_token_array.o

oc-CI: compiler-CI.o parser-CI.o option_parser-CI.o lexer-CI.o build_system-CI.o dependency_graph-CI.o symtab-CI.o heapstack-CI.o type_system-CI.o ast-CI.o cfg-CI.o basic_block-CI.o static_analyzer-CI.o lexstack-CI.o instruction-CI.o heap_queue-CI.o preprocessor-CI.o dynamic_array-CI.o hash_set-CI.o dynamic_integer_array-CI.o lightstack-CI.o optimizer-CI.o instruction_selector-CI.o simulator-CI.o use_count_tracker-CI.o jump_table-CI.o stack_data_area-CI.o register_allocator-CI.o instruction_scheduler-CI.o interference_graph-CI.o assembler-CI.o dynamic_string-CI.o nesting_stack-CI.o postprocessor-CI.o data_dependency_graph-CI.o max_priority_queue-CI.o min_priority_queue-CI.o dynamic_set-CI.o ollie_token_array-CI.o local_constant-CI.o parameter_result_array-CI.o phi_parameter_array-CI.o value_numbering_table-CI.o graph_analyzer-CI.o variable_mapping-CI.o
	$(CC) -o $(OUT_CI)/oc $(OUT_CI)/compiler.o $(OUT_CI)/parser.o $(OUT_CI)/option_parser.o $(OUT_CI)/lexer.o $(OUT_CI)/build_system.o $(OUT_CI)/dependency_graph.o $(OUT_CI)/heapstack.o $(OUT_CI)/lexstack.o $(OUT_CI)/symtab.o $(OUT_CI)/type_system.o $(OUT_CI)/ast.o $(OUT_CI)/cfg.o $(OUT_CI)/basic_block.o $(OUT_CI)/static_analyzer.o $(OUT_CI)/instruction.o $(OUT_CI)/heap_queue.o $(OUT_CI)/preprocessor.o $(OUT_CI)/dynamic_array.o $(OUT_CI)/hash_set.o $(OUT_CI)/dynamic_integer_array.o $(OUT_CI)/lightstack.o $(OUT_CI)/optimizer.o $(OUT_CI)/instruction_selector.o $(OUT_CI)/simulator.o $(OUT_CI)/use_count_tracker.o $(OUT_CI)/jump_table.o $(OUT_CI)/stack_data_area.o $(OUT_CI)/register_allocator.o $(OUT_CI)/instruction_scheduler.o $(OUT_CI)/interference_graph.o $(OUT_CI)/assembler-CI.o $(OUT_CI)/dynamic_string.o $(OUT_CI)/nesting_stack.o $(OUT_CI)/postprocessor.o $(OUT_CI)/data_dependency_graph.o $(OUT_CI)/max_priority_queue.o $(OUT_CI)/min_priority_queue.o $(OUT_CI)/dynamic_set.o $(OUT_CI)/ollie_token_array.o $(OUT_CI)/local_constant.o $(OUT_CI)/parameter_result_array.o $(OUT_CI)/phi_parameter_array.o $(OUT_CI)/value_numbering_table.o $(OUT_CI)/graph_analyzer.o $(OUT_CI)/variable_mapping.o

oc_debug-CI: compiler-CId.o parser-CId.o option_parser-CId.o lexer-CId.o build_system-CId.o dependency_graph-CId.o symtab-CId.o heapstack-CId.o type_system-CId.o ast-CId.o cfg-CId.o basic_block-CId.o static_analyzer-CId.o lexstack-CId.o instruction-CId.o heap_queue-CId.o preprocessor-CId.o dynamic_array-CId.o hash_set-CId.o dynamic_integer_array-CId.o lightstack-CId.o optimizer-CId.o instruction_selector-CId.o simulator-CId.o use_count_tracker-CId.o jump_table-CId.o stack_data_area-CId.o register_allocator-CId.o instruction_scheduler-CId.o interference_graph-CId.o assembler-CId.o dynamic_string-CId.o nesting_stack-CId.o postprocessor-CId.o data_dependency_graph-CId.o max_priority_queue-CId.o min_priority_queue-CId.o dynamic_set-CId.o ollie_token_array-CId.o local_constant-CId.o parameter_result_array-CId.o phi_parameter_array-CId.o value_numbering_table-CId.o graph_analyzer-CId.o variable_mapping-CId.o
	$(CC) -o $(OUT_CI)/ocd $(OUT_CI)/compilerd.o $(OUT_CI)/parserd.o $(OUT_CI)/option_parserd.o $(OUT_CI)/lexerd.o $(OUT_CI)/build_systemd.o $(OUT_CI)/dependency_graphd.o $(OUT_CI)/heapstackd.o $(OUT_CI)/lexstackd.o $(OUT_CI)/symtabd.o $(OUT_CI)/type_systemd.o $(OUT_CI)/astd.o $(OUT_CI)/cfgd.o $(OUT_CI)/basic_blockd.o $(OUT_CI)/static_analyzerd.o $(OUT_CI)/instructiond.o $(OUT_CI)/heap_queued.o $(OUT_CI)/preprocessord.o $(OUT_CI)/dynamic_arrayd.o $(OUT_CI)/hash_setd.o $(OUT_CI)/dynamic_integer_arrayd.o $(OUT_CI)/lightstackd.o $(OUT_CI)/optimizerd.o $(OUT_CI)/instruction_selectord.o $(OUT_CI)/simulatord.o $(OUT_CI)/use_count_trackerd.o $(OUT_CI)/jump_tabled.o $(OUT_CI)/stack_data_aread.o $(OUT_CI)/register_allocatord.o $(OUT_CI)/instruction_schedulerd.o $(OUT_CI)/interference_graphd.o $(OUT_CI)/assembler-CId.o $(OUT_CI)/dynamic_stringd.o $(OUT_CI)/nesting_stackd.o $(OUT_CI)/postprocessord.o $(OUT_CI)/data_dependency_graphd.o $(OUT_CI)/max_priority_queued.o $(OUT_CI)/min_priority_queued.o $(OUT_CI)/dynamic_setd.o $(OUT_CI)/ollie_token_arrayd.o $(OUT_CI)/local_constantd.o $(OUT_CI)/parameter_result_arrayd.o $(OUT_CI)/phi_parameter_arrayd.o $(OUT_CI)/value_numbering_tabled.o $(OUT_CI)/graph_analyzerd.o $(OUT_CI)/variable_mappingd.o

stest-CI: symtab_test-CI
	$(OUT_CI)/symtab_test

hash_test-CI: hash_set_test-CI
	$(OUT_CI)/hash_set_test

preproc_test-CI: preprocessor_test-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/preprocessor_test -i -d -f

priority_queue_test-CI: priority_queue_test-CI.o max_priority_queue-CI.o min_priority_queue-CI.o heap_queue-CI.o
	$(CC) -o $(OUT_CI)/priority_queue_test $(OUT_CI)/priority_queue_test.o $(OUT_CI)/max_priority_queue.o $(OUT_CI)/heap_queue.o $(OUT_CI)/min_priority_queue.o

test_data_area-CI: stack_data_area_test-CI
	$(OUT_CI)/stack_data_area_test -f ./oc/test_files/data_area_test_input.ol

ptest-CI: parser_test-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/parser_test -i -d -f

test_priority_queues-CI: priority_queue_test-CI
	$(OUT_CI)/priority_queue_test

front_test-CI: front_end_test-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/front_end_test -i -d -f

middle_test-CI: middle_end_test-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/middle_end_test -i -d -f

selector_test-CI: instruction_selector_test-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/instruction_selector_test -i -d -f

ollie_run_validation-CI: ollie_run_validator-CI oc-CI
	$(OUT_CI)/ollie_run_validator 4 $(SINGLE_FILE_TEST_DIRECTORY) $(MULTI_FILE_TEST_DIRECTORY) $(OUT_CI)

# A memory check run will use valgrind and run a C test that checks each file individually for memory errors
memory_check-CI: oc_debug-CI memory_checker-CI
	$(OUT_CI)/memory_checker 4 $(SINGLE_FILE_TEST_DIRECTORY) $(MULTI_FILE_TEST_DIRECTORY) $(OUT_CI)

compiler_test-CI: oc-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/oc -s -t -@ -i -d -f

compiler_test-non-timed-CI: oc-CI
	find $(SINGLE_FILE_TEST_DIRECTORY) -maxdepth 1 -type f | sort | xargs -n 1 $(OUT_CI)/oc -s -@ -i -d -f

array_test-CI: dynamic_array_test-CI
	$(OUT_CI)/dynamic_array_test

set_test-CI: dynamic_set_test-CI
	$(OUT_CI)/dynamic_set_test

string_test-CI: dynamic_string_test-CI
	$(OUT_CI)/dynamic_string_test

interference_graph_test-CI: interference_graph_tester-CI
	$(OUT_CI)/interference_graph_test

############################################################## CLEAN UTILITY(LOCAL ONLY) ###############################################

clean:
	rm -f $(OUT_LOCAL)/*
