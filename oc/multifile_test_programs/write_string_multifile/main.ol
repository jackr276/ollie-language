/**
 * Author: Jack Robbins
 * Basic invocation of the string tester
 */

$import "string";

pub fn main() -> i32 {
	let string:char* = "Hello World\n";

	OUNIT: [exit_status = 12]
	ret @write_string(1, string, 12);
}
