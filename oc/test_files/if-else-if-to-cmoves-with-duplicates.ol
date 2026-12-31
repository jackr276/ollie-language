/**
 * Author: Jack Robbins
 * Test our ability to handle duplicated values for if-else-if to conditional moves
 */


pub fn to_cond_moves(x:i32) -> i32 {
	let value:i32 = 77;
	declare result:i32;

	if(x == 4){
		result = 3;
	} else if (x == 3){
		result = value;
	} else {
		result = value;
	}

	ret result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 77]
	ret @to_cond_moves(5);
}
