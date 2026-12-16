# Clock
create_clock -period 0 [get_ports {clk}]

# Apply a 300ps uncertainty to the clock for setup and a 250ps uncertainty for hold. A larger hold
# uncertainty makes the fastest register-to-register paths inside a cluster (a register feeding
# itself through a LUT) violate hold, which the router cannot fix without leaving the cluster.
set_clock_uncertainty -setup -to [get_clocks {clk}] 0.3
set_clock_uncertainty -hold -to [get_clocks {clk}] 0.25

# Constrain all I/Os
set_input_delay -clock clk -max 0 [get_ports {*}]
set_output_delay -clock clk -max 0 [get_ports {*}]