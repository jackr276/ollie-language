/**
 * Author: Jack Robbins
 * Test and if-else-if chain with an internal conditional to see if we can handle it
 */


pub fn if_else_chain(x:i32, y:i32) -> i32 {
	let result:mut i32 = 5;

	if(x == 0){
		if(y == 3){
			result = 7;
		}

	} else {
		result = 4;
	}

	ret result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 7]
	ret @if_else_chain(0, 3);
}
