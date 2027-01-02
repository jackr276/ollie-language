/**
 * Author: Jack Robbins
 * Test a case where we are able to simulate an in statement that was converted to conditional moves
 */


pub fn simulated_in() -> i32 {
	let x:f32 = 15.12;

	ret x in (111.9, -120.2, 71.0, 15.12, 19.123421352);
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 1]
	ret @simulated_in();
}
