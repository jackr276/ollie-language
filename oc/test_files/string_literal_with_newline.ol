/**
 * Author: Jack Robbins
 * Test the case where we have a string literal with a newline
 */

pub fn main() -> i32 {
	let literal:char* = "Hello World\n";

	OUNIT: [exit_status = 10]
	ret literal[11];
}
