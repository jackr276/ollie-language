/**
 * Author: Jack Robbins
 * This test file tests all escape chars just to be sure that they all work
 */


pub fn main() -> i32 {
	let escape_char_str:char* = "\a\b\t\n\v\f\r\\";
	let result:mut i32 = 0;

	for(let i:mut i32 = 0; i < 8; i++){
		result += escape_char_str[i];
	}


	OUNIT: [exit_status = 162]
	ret result;
}
