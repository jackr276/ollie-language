/**
 * Author: Jack Robbins
 * Test the simulator where we're dealing with integer comparions. This test
 * covers all of the relational operators when we have two of the same operands
 */

pub fn simulate_equals(x:i32) -> i32 {
	let y:i32 = x;

	if(x == y) {
		ret -1;
	} else {
		ret 11;
	}
}


pub fn simulate_not_equals(x:i32) -> i32 {
	let y:i32 = x;

	if(x != y) {
		ret -1555;
	} else {
		ret 10;
	}
}


pub fn simulate_g_than(x:i32) -> i32 {
	let y:i32 = x;

	if(x > y) {
		ret -3333333;
	} else {
		ret 5;
	}
}

pub fn simulate_g_than_or_eq(x:i32) -> i32 {
	let y:i32 = x;

	if(x >= y) {
		ret 7;
	} else {
		ret -10000;
	}
}


pub fn simulate_l_than(x:i32) -> i32 {
	let y:i32 = x;

	if(x < y) {
		ret -3333333;
	} else {
		ret 17;
	}
}


pub fn simulate_l_than_or_eq(x:i32) -> i32 {
	let y:i32 = x;

	if(x <= y) {
		ret 1;
	} else {
		ret -3333333;
	}
}


pub fn main() -> i32 {
	//Should return -1 + 10 + 5 + 7 + 17 + 1
	OUNIT: [exit_status = 39]
	ret @simulate_equals(8)
		+ @simulate_not_equals(9)
		+ @simulate_g_than(10)
		+ @simulate_g_than_or_eq(11)
		+ @simulate_l_than(12)
		+ @simulate_l_than_or_eq(13);
}
