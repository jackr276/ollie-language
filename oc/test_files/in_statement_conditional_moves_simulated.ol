/**
 * Author: Jack Robbins
 * Test a case where we are able to simulate an in statement that was converted to conditional moves
 */


pub fn simulated_in() -> i32 {
	let x:i32 = 15;

	ret x in (111, -120, 71, 15, 19);
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 1]
	ret @simulated_in();
}
