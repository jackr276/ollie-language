/**
 * Author: Jack Robbins
 * Test a case where we have an in statement that is to be converted to an if-else-if statement
 * with an even number of records and one float thrown in just for fun
 */
 

pub fn tester(x:i32) -> i32 {
	if(x in (-15, 33, 555, 176, 777, 55.555, 911, 222)){
		ret 77;
	} else {
		ret 88;
	}
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 88]
	ret @tester(910);
}
