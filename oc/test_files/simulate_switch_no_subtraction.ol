/**
 * Author: Jack Robbins
 * Test our ability to simulate a switch statement when there is no subtraction
 * required(range starts at 0)
 */


pub fn simulate_switch() -> i32 {
	let x:i32 = 5;

	switch(x) {
		case 11 -> {
			ret 5;
		}

		case 12 -> {
			ret 55;
		}

		case 0 -> {
			ret 0;
		}

		case 5 -> {
			ret 15;
		}

		default -> {
			ret -1;
		}
	}
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 15]
	ret @simulate_switch();
}
