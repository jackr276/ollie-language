/**
 * Author: Jack Robbins
 * Test an if-else-if assignment case where it is deemed profitable to convert
 * these into conditional moves
 */

pub fn to_cond_moves(x:i32) -> i32 {
	declare result:i32;

	if(x < 0){
		result = 1;
	} else if (x < 2) {
		result = 2;
	} else if (x < 3) {
		result = 3;
	} else {
		result = 4;
	}

	ret result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 4]
	ret @to_cond_moves(5);
}
