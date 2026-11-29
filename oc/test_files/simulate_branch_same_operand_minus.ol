/**
 * Author: Jack Robbins
 * Test our ability to simulate a branch on subtraction where the operands are two identical integers
 */


pub fn same_operand(x:i32) -> i32 {
	if(x - x) {
		ret 11;
	} else {
		ret 7;
	}
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 7]
	ret @same_operand(-55);
}
