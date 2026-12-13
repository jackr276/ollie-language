/**
 * Author: Jack Robbins
 * Test a case where we are doing floating point conditional assignment that cannot be converted into 
 * a conditional move
 */


pub fn dummy() -> i32 {
	ret 0;
}


pub fn float_conditional_assignment(x:f32) -> i32 {
	declare result:i32;

	if(x != 3) {
		result = 5;
		@dummy();

	} else {
		result = 6;
	}

	ret result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 5]
	ret @float_conditional_assignment(5.55);
}

