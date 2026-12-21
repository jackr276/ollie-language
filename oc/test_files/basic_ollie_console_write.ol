/**
 * Author: Jack Robbins
 * Test a basic ollie console write
 */


pub fn write_string(string:char*, length:i32) -> i32 {
	ret <i32>syscall(1, 1, <u64>string, length);
}


pub fn main() -> i32 {
	let string:char* = "Hello World\n";

	OUNIT: [exit_status = 12]
	ret @write_string(string, 12);
}
