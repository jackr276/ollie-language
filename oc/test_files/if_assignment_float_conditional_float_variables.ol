/**
 * Author: Jack Robbins
 * Test float conditionals in if assignments where we have variable assignments to test 
 * our float-specific logic
 */

pub fn float_if_assignment(x:f32, y:f32, z:f32) -> f32 {
	declare result:mut f32;

	if(x != 5) {
		result = y;
	} else {
		result = z;
	}

	ret result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 8]
	ret @float_if_assignment(4.44, 8, 9);
}
