/**
 * Author: Jack Robbins
 * Demonstrate an if assignment that we are unable to convert into floating moves
 */


pub fn if_assignment(x:i32) -> i32 {
	declare y:i32;
	let z:mut i32 = 5;

	if (x == 0){
		y = 3;
		z += y;

	} else {
		y = 4;
		z -= y;
	}

	ret y * z;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 24]
	ret @if_assignment(0);
}
