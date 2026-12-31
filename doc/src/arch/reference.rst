.. _arch_reference:

Architecture Reference
======================
This section provides a detailed reference for the FPGA Architecture description used by VTR.
The Architecture description uses XML as its representation format.

As a convention, curly brackets ``{`` ``}`` represents an option with each option separated by ``|``.  For example, ``a={1 | 2 | open}`` means field ``a`` can take a value of ``1``, ``2``, or ``open``.

.. _arch_top_level_tags:

Top Level Tags
--------------
The first tag in all architecture files is the ``<architecture>`` tag.
This tag contains all other tags in the architecture file.
The architecture tag contains the following tags:

* ``<models>``
* ``<tiles>``
* ``<layout>``
* ``<device>``
* ``<switchlist>``
* ``<segmentlist>``
* ``<directlist>``
* ``<complexblocklist>``
* ``<noc>``

.. _arch_models:

Recognized BLIF Models (<models>)
---------------------------------
The ``<models>`` tag contains ``<model name="string" never_prune="string">`` tags.
Each ``<model>`` tag describes the BLIF ``.subckt`` model names that are accepted by the FPGA architecture.
The name of the model must match the corresponding name of the BLIF model.

The never_prune flag is optional and can be either:

* false (default)
* true

Normally blocks with no output nets are pruned away by the netlist sweepers in vpr (removed from the netlist); this is the default behaviour. If never_prune = "true" is set on a model, then blocks that are instances of that model will not be swept away during netlist cleanup. This can be helpful for some special blocks that do have only input nets and are required to be placed on the device for some features to be active, so space on the chip is still reserved for them, despite them not driving any connection.
One example is the IDELAYCTRL of the Series7 devices, which takes as input a reference clock and internally controls and synchronizes all the IDELAYs in a specific clock region, with no output net necessary for it to function correctly.

.. note::
    Standard blif structures (``.names``, ``.latch``, ``.input``, ``.output``) are accepted by default, so these models should not be described in the <models> tag.

Each model tag must contain 2 tags: ``<input_ports>`` and ``<output_ports>``.
Each of these contains ``<port>`` tags:

.. arch:tag:: <port name="string" is_clock="{0 | 1}" clock="string" combinational_sink_ports="string1 string2 ..."/>

    :req_param name: The port name.

    :opt_param is_clock: Identifies if the port is a clock port.

        .. seealso:: The :ref:`Primitive Timing Modelling Tutorial <arch_model_timing_tutorial>` for usage of ``is_clock`` to model clock control blocks  such as clock generators, clock buffers/gates and clock muxes.

        Default: ``0``

    :opt_param clock: Indicates the port is sequential and controlled by the specified clock (which must be another port on the model marked with ``is_clock=1``). Default: port is treated as combinational (if unspecified)

    :opt_param combinational_sink_ports: A space-separated list of output ports which are combinationally connected to the current input port. Default: No combinational connections (if unspecified)

    Defines the port for a model.

An example models section containing a combinational primitive ``adder`` and a sequential primitive ``single_port_ram`` follows:

.. code-block:: xml

    <models>
      <model name="single_port_ram">
        <input_ports>
          <port name="we" clock="clk" />
          <port name="addr" clock="clk" combinational_sink_ports="out"/>
          <port name="data" clock="clk" combinational_sink_ports="out"/>
          <port name="clk" is_clock="1"/>
        </input_ports>
        <output_ports>
          <port name="out" clock="clk"/>
        </output_ports>
      </model>

      <model name="adder">
        <input_ports>
          <port name="a" combinational_sink_ports="cout sumout"/>
          <port name="b" combinational_sink_ports="cout sumout"/>
          <port name="cin" combinational_sink_ports="cout sumout"/>
        </input_ports>
        <output_ports>
          <port name="cout"/>
          <port name="sumout"/>
        </output_ports>
      </model>
    </models>

Note that for ``single_port_ram`` above, the ports ``we``, ``addr``, ``data``, and ``out`` are sequential since they have a clock specified.
Additionally ``addr`` and ``data`` are shown to be combinationally connected to ``out``; this corresponds to an internal timing path between the ``addr`` and ``data`` input registers, and the ``out`` output registers.

For the ``adder`` the input ports ``a``, ``b`` and ``cin`` are each combinationally connected to the output ports ``cout`` and ``sumout`` (the adder is a purely combinational primitive).

.. seealso:: For more examples of primitive timing modeling specifications see the :ref:`arch_model_timing_tutorial`

.. _arch_global_info:

Global FPGA Information
-----------------------

.. arch:tag:: <tiles>content</tiles>

    Content inside this tag contains a group of ``<pb_type>`` tags that specify the types of functional blocks and their properties.

.. arch:tag:: <layout/>

    Content inside this tag specifies device grid layout.

    .. seealso:: :ref:`arch_grid_layout`

.. arch:tag:: <layer die='int'>content</layer>
    
    Content inside this tag specifies the layout of a single (2D) die; using multiple layer tags one can describe multi-die FPGAs (e.g. 3D stacked FPGAs).

.. arch:tag:: <device>content</device>

    Content inside this tag specifies device information.

    .. seealso:: :ref:`arch_device_info`

.. arch:tag:: <switchlist>content</switchlist>

    Content inside this tag contains a group of <switch> tags that specify the types of switches and their properties.

.. arch:tag:: <segmentlist>content</segmentlist>

    Content inside this tag contains a group of <segment> tags that specify the types of wire segments and their properties.

.. arch:tag:: <complexblocklist>content</complexblocklist>

    Content inside this tag contains a group of ``<pb_type>`` tags that specify the types of functional blocks and their properties.

.. arch:tag:: <noc link_bandwidth="float" link_latency="float" router_latency="float" noc_router_tile_name="string">content</noc>
    
    Content inside this tag specifies the Network-on-Chip (NoC) architecture on the FPGA device and its properties.

.. _arch_grid_layout:

FPGA Grid Layout
----------------
The valid tags within the ``<layout>`` tag are:

.. arch:tag:: <auto_layout aspect_ratio="float">

    :opt_param aspect_ratio:
        The device grid's target aspect ratio (:math:`width / height`)

        **Default**: ``1.0``

    Defines a scalable device grid layout which can be automatically scaled to a desired size.

    .. note:: At most one ``<auto_layout>`` can be specified.

.. _fixed_arch_grid_layout:

.. arch:tag:: <fixed_layout name="string" width="int" height="int">

    :req_param name:
        The unique name identifying this device grid layout.

    :req_param width:
        The device grid width

    :req_param height:
        The device grid height

    Defines a device grid layout with fixed dimensions.

    .. note:: Multiple ``<fixed_layout>`` tags can be specified.

Each ``<auto_layout>`` or ``<fixed_layout>`` tag should contain a set of grid location tags.

FPGA Layer Information
----------------
The layer tag is an optional tag to specify multi-die FPGAs. If not specified, a single-die FPGA with a single die (with index 0) is assumed.

.. arch:tag:: <layer die="int">
    
    :opt_param die:
        Specifies the index of the die; index 0 is assumed to be at the bottom of a stack. 

        **Default**: ``0``

    .. note:: If die number left unspecified, a single-die FPGA (die number = 0) is assumed.
    
    .. code-block:: xml

        <!-- Describe 3D FPGA using layer tag -->
        <fixed_layout name="3D-FPGA" width="device_width" height="device_height">
            <!-- First die (base die) -->
            <layer die="0"/>
                <!-- Specify base die Grid layout (e.g., fill with Network-on-Chips) -->
                <fill type="NoC">
            </layer>
            <!-- Second die (upper die) -->
            <layer die="1">
                <!-- Specify upper die Grid layout (e.g., fill with logic blocks) -->
                <fill type="LAB">
            </layer>
        </fixed_layout>

    .. note:: Note that all dice have the same width and height. Since we can always fill unused parts of a die with EMPTY blocks this does not restrict us to have the same usable area on each die.

Grid Location Priorities
~~~~~~~~~~~~~~~~~~~~~~~~
Each grid location specification has an associated numeric *priority*.
Larger priority location specifications override those with lower priority.

.. note:: If a grid block is partially overlapped by another block with higher priority the entire lower priority block is removed from the grid.

Empty Grid Locations
~~~~~~~~~~~~~~~~~~~~
Empty grid locations can be specified using the special block type ``EMPTY``.

.. note:: All grid locations default to ``EMPTY`` unless otherwise specified.

TSV Hole Grid Locations
~~~~~~~~~~~~~~~~~~~~~~~
In multi-die devices, through-silicon via (TSV) holes reserved for power delivery occupy silicon area and prevent inter-layer connectivity at those grid locations.
These regions are modeled as ordinary tiles (with any name) placed in the device layout at the corresponding grid locations.

The tile should use ``pattern="custom"`` in ``<switchblock_locations>`` with ``<sb_loc type="straight_short">`` entries at each switchblock location.
This electrically shorts routing wires straight-through using same-track (ptc) connections.
The tile should typically also set ``Fc = 0`` so that no block-pin routing connections are created.

VPR skips inter-layer scatter-gather links when either the gather or scatter endpoint has a short switchblock type (``horizontal_short``, ``vertical_short``, or ``straight_short``).

Example of a TSV hole tile:

.. code-block:: xml

    <tile name="tsv_hole" height="2" width="2" area="0">
        <switchblock_locations pattern="custom">
            <sb_loc type="straight_short" xoffset="0" yoffset="0"/>
            <sb_loc type="straight_short" xoffset="0" yoffset="1"/>
            <sb_loc type="straight_short" xoffset="1" yoffset="0"/>
            <sb_loc type="straight_short" xoffset="1" yoffset="1"/>
        </switchblock_locations>
        <sub_tile name="tsv_hole">
            <equivalent_sites>
                <site pb_type="tsv_hole"/>
            </equivalent_sites>
            <input name="I" num_pins="1"/>
            <output name="O" num_pins="1"/>
            <fc in_type="abs" in_val="0" out_type="abs" out_val="0"/>
        </sub_tile>
    </tile>

.. _grid_expressions:

Grid Location Expressions
~~~~~~~~~~~~~~~~~~~~~~~~~
Some grid location tags have attributes (e.g. ``startx``) which take an *expression* as their argument.
An *expression* can be an integer constant, or simple mathematical formula evaluated when constructing the device grid.

Supported operators include: ``+``, ``-``, ``*``, ``/``, along with ``(`` and ``)`` to override the default evaluation order.
Expressions may contain numeric constants (e.g. ``7``) and the following special variables:

* ``W``: The width of the device
* ``H``: The height of the device
* ``w``: The width of the current block type
* ``h``: The height of the current block type

.. warning:: All expressions are evaluated as integers, so operations such as division may have their result truncated.

As an example consider the expression ``W/2 - w/2``.
For a device width of 10 and a block type of width 3, this would be evaluated as :math:`\lfloor \frac{W}{2} \rfloor - \lfloor \frac{w}{2} \rfloor  = \lfloor \frac{10}{2} \rfloor - \lfloor \frac{3}{2} \rfloor = 5 - 1 = 4`.

Grid Location Tags
~~~~~~~~~~~~~~~~~~

.. arch:tag:: <fill type="string" priority="int"/>

    :req_param type:
        The name of the top-level complex block type (i.e. ``<pb_type>``) being specified.

    :req_param priority:
        The priority of this layout specification.
        Tags with higher priority override those with lower priority.

    Fills the device grid with the specified block type.

    Example:

    .. code-block:: xml

        <!-- Fill the device with CLB blocks -->
        <fill type="CLB" priority="1"/>

    .. figure:: fill_fpga_grid.*

        <fill> CLB example

.. arch:tag:: <perimeter type="string" priority="int"/>

    :req_param type:
        The name of the top-level complex block type (i.e. ``<pb_type>``) being specified.

    :req_param priority:
        The priority of this layout specification.
        Tags with higher priority override those with lower priority.

    Sets the perimeter of the device (i.e. edges) to the specified block type.

    .. note:: The perimeter includes the corners

    Example:

    .. code-block:: xml

        <!-- Create io blocks around the device perimeter -->
        <perimeter type="io" priority="10"/>

    .. figure:: perimeter_fpga_grid.*

        <perimeter> io example

.. arch:tag:: <corners type="string" priority="int"/>

    :req_param type:
        The name of the top-level complex block type (i.e. ``<pb_type>``) being specified.

    :req_param priority:
        The priority of this layout specification.
        Tags with higher priority override those with lower priority.

    Sets the corners of the device to the specified block type.

    Example:

    .. code-block:: xml

        <!-- Create PLL blocks at all corners -->
        <corners type="PLL" priority="20"/>

    .. figure:: corners_fpga_grid.*

        <corners> PLL example

.. arch:tag:: <single type="string" priority="int" x="expr" y="expr"/>

    :req_param type:
        The name of the top-level complex block type (i.e. ``<pb_type>``) being specified.

    :req_param priority:
        The priority of this layout specification.
        Tags with higher priority override those with lower priority.

    :req_param x:
        The horizontal position of the block type instance.

    :req_param y:
        The vertical position of the block type instance.

    Specifies a single instance of the block type at a single grid location.

    Example:

    .. code-block:: xml

        <!-- Create a single instance of a PCIE block (width 3, height 5)
             at location (1,1)-->
        <single type="PCIE" x="1" y="1" priority="20"/>

    .. figure:: single_fpga_grid.*

        <single> PCIE example

.. arch:tag:: <col type="string" priority="int" startx="expr" repeatx="expr" starty="expr" incry="expr"/>

    :req_param type:
        The name of the top-level complex block type (i.e. ``<pb_type>``) being specified.

    :req_param priority:
        The priority of this layout specification.
        Tags with higher priority override those with lower priority.

    :req_param startx:
        An expression specifying the horizontal starting position of the column.

    :opt_param repeatx:
        An expression specifying the horizontal repeat factor of the column.

    :opt_param starty:
        An expression specifying the vertical starting offset of the column.

        **Default:** ``0``

    :opt_param incry:
        An expression specifying the vertical increment between block instantiations within the region.

        **Default:** ``h``

    Creates a column of the specified block type at ``startx``.

    If ``repeatx`` is specified the column will be repeated wherever :math:`x = startx + k \cdot repeatx`, is satisfied for any positive integer :math:`k`.

    A non-zero ``starty`` is typically used if a ``<perimeter>`` tag is specified to adjust the starting position of blocks with height > 1.

    Example:

    .. code-block:: xml

        <!-- Create a column of RAMs starting at column 2, and
             repeating every 3 columns -->
        <col type="RAM" startx="2" repeatx="3" priority="3"/>

    .. figure:: col_fpga_grid.*

        <col> RAM example

    Example:

    .. code-block:: xml

        <!-- Create IO's around the device perimeter -->
        <perimeter type="io" priority="10"/>

        <!-- Create a column of RAMs starting at column 2, and
             repeating every 3 columns. Note that a vertical offset
             of 1 is needed to avoid overlapping the IOs-->
        <col type="RAM" startx="2" repeatx="3" starty="1" priority="3"/>

    .. figure:: col_perim_fpga_grid.*

        <col> RAM and <perimeter> io example

.. arch:tag:: <row type="string" priority="int" starty="expr" repeaty="expr" startx="expr" incrx="expr"/>

    :req_param type:
        The name of the top-level complex block type (i.e. ``<pb_type>``) being specified.

    :req_param priority:
        The priority of this layout specification.
        Tags with higher priority override those with lower priority.

    :req_param starty:
        An expression specifying the vertical starting position of the row.

    :opt_param repeaty:
        An expression specifying the vertical repeat factor of the row.

    :opt_param startx:
        An expression specifying the horizontal starting offset of the row.

        **Default:** ``0``

    :opt_param incrx:
        An expression specifying the horizontal increment between block instantiations within the region.

        **Default:** ``w``

    Creates a row of the specified block type at ``starty``.

    If ``repeaty`` is specified the row will be repeated wherever :math:`y = starty + k \cdot repeaty`, is satisfied for any positive integer :math:`k`.

    A non-zero ``startx`` is typically used if a ``<perimeter>`` tag is specified to adjust the starting position of blocks with width > 1.

    Example:

    .. code-block:: xml

        <!-- Create a row of DSPs (width 1, height 3) at
             row 1 and repeating every 7th row -->
        <row type="DSP" starty="1" repeaty="7" priority="3"/>

    .. figure:: row_fpga_grid.*

        <row> DSP example

.. arch:tag:: <region type="string" priority="int" startx="expr" endx="expr" repeatx="expr" incrx="expr" starty="expr" endy="expr" repeaty="expr" incry="expr"/>

    :req_param type:
        The name of the top-level complex block type (i.e. ``<pb_type>``) being specified.

    :req_param priority:
        The priority of this layout specification.
        Tags with higher priority override those with lower priority.

    :opt_param startx:
        An expression specifying the horizontal starting position of the region (inclusive).

        **Default:** ``0``

    :opt_param endx:
        An expression specifying the horizontal ending position of the region (inclusive).

        **Default:** ``W - 1``

    :opt_param repeatx:
        An expression specifying the horizontal repeat factor of the column.

    :opt_param incrx:
        An expression specifying the horizontal increment between block instantiations within the region.

        **Default:** ``w``

    :opt_param starty:
        An expression specifying the vertical starting position of the region (inclusive).

        **Default:** ``0``

    :opt_param endy:
        An expression specifying the vertical ending position of the region (inclusive).

        **Default:** ``H - 1``

    :opt_param repeaty:
        An expression specifying the vertical repeat factor of the column.

    :opt_param incry:
        An expression specifying the vertical increment between block instantiations within the region.

        **Default:** ``h``


    Fills the rectangular region defined by (``startx``, ``starty``) and (``endx``, ``endy``) with the specified block type.

    .. note:: ``endx`` and ``endy`` are included in the region

    If ``repeatx`` is specified the region will be repeated wherever :math:`x = startx + k_1*repeatx`, is satisfied for any positive integer :math:`k_1`.

    If ``repeaty`` is specified the region will be repeated wherever :math:`y = starty + k_2*repeaty`, is satisfied for any positive integer :math:`k_2`.


    Example:

    .. code-block:: xml

        <!-- Fill RAMs within the rectangular region bounded by (1,1) and (5,4) -->
        <region type="RAM" startx="1" endx="5" starty="1" endy="4" priority="4"/>

    .. figure:: region_single_fpga_grid.*

        <region> RAM example

    Example:

    .. code-block:: xml

        <!-- Create RAMs every 2nd column within the rectangular region bounded
             by (1,1) and (5,4) -->
        <region type="RAM" startx="1" endx="5" starty="1" endy="4" incrx="2" priority="4"/>

    .. figure:: region_incr_fpga_grid.*

        <region> RAM increment example

    Example:

    .. code-block:: xml

        <!-- Fill RAMs within a rectangular 2x4 region and repeat every 3 horizontal
             and 5 vertical units -->
        <region type="RAM" startx="1" endx="2" starty="1" endy="4" repeatx="3" repeaty="5" priority="4"/>

    .. figure:: region_repeat_fpga_grid.*

        <region> RAM repeat example

    Example:

    .. code-block:: xml

        <!-- Create a 3x3 mesh of NoC routers (width 2, height 2) whose relative positions
             will scale with the device dimensions -->
        <region type="NoC" startx="W/4 - w/2" starty="H/4 - h/2" incrx="W/4" incry="H/4" priority="3"/>

    .. figure:: region_incr_mesh_fpga_grid.*

        <region> NoC mesh example

Grid Layout Example
~~~~~~~~~~~~~~~~~~~

.. code-block:: xml

    <layout>
        <!-- Specifies an auto-scaling square FPGA floorplan -->
        <auto_layout aspect_ratio="1.0">
            <!-- Create I/Os around the device perimeter -->
            <perimeter type="io" priority="10"/>

            <!-- Nothing in the corners -->
            <corners type="EMPTY" priority="100"/>

            <!-- Create a column of RAMs starting at column 2, and
                 repeating every 3 columns. Note that a vertical offset (starty)
                 of 1 is needed to avoid overlapping the IOs-->
            <col type="RAM" startx="2" repeatx="3" starty="1" priority="3"/>

            <!-- Create a single PCIE block along the bottom, overriding
                 I/O and RAM slots -->
            <single type="PCIE" x="3" y="0" priority="20"/>

            <!-- Create an additional row of I/Os just above the PCIE,
                 which will not override RAMs -->
            <row type="io" starty="5" priority="2"/>

            <!-- Fill remaining with CLBs -->
            <fill type="CLB" priority="1"/>
        </auto_layout>
    </layout>

.. figure:: fpga_grid_example.*

    Example FPGA grid


.. arch:tag:: <interposer_cut x="expr" y="expr"/>

    :opt_param x: Specifies the x-coordinate of a vertical interposer cut. Value is an expression (see :ref:`grid_expressions`); variables ``W`` and ``H`` are device width and height.
    :opt_param y: Specifies the y-coordinate of a horizontal interposer cut. Value is an expression (see :ref:`grid_expressions`); variables ``W`` and ``H`` are device width and height.

    .. note:: Exactly one of the ``x`` or ``y`` attributes must be specified.

    Defines an interposer cut for modelling 2.5D interposer-based architectures. An interposer cut will cut all connections at the given location along the specified axis, leaving the two sides completely unconnected.
    To reconnect the two sides, this tag can have multiple ``<interdie_wire>`` tags as children to specify the connection between the two sides.
    This tag may appear inside ``<auto_layout>`` or ``<fixed_layout>`` as a grid location tag.

.. arch:tag:: <interdie_wire sg_name="string" sg_link="string" offset_start="int" offset_end="int" offset_increment="int" num="expr" along_start="expr" along_end="expr" along_repeat="expr" along_incr="expr"/>

    :req_param sg_name: Name of the scatter-gather pattern to be used for the interdie connection.
    :req_param sg_link: Name of the scatter-gather link to be used for the interdie connection.
    :req_param offset_start: Starting point of scatter-gather instantiations. Must be smaller than 'offset_end'.
    :req_param offset_end: Ending point of scatter-gather instantiations. Must be larger than 'offset_start'.
    :req_param offset_increment: Increment/distance between scatter-gather instantiations. Must be a positive number.
    :req_param num: Number of scatter-gather instantiations per switchblock location. May be an integer or a formula; the variable ``W`` denotes the routing channel width when the expression is evaluated.
    :opt_param along_start:
        An expression specifying the starting position (inclusive) along the cut at which this interdie wire is instantiated.
        For a vertical cut (``x``) this is a y-coordinate; for a horizontal cut (``y``) this is an x-coordinate.
        Value is an expression (see :ref:`grid_expressions`); variables ``W`` and ``H`` are device width and height.

        **Default:** ``0``

    :opt_param along_end:
        An expression specifying the ending position (inclusive) along the cut at which this interdie wire is instantiated.

        **Default:** ``H-1`` for a vertical cut, ``W-1`` for a horizontal cut

    :opt_param along_repeat:
        An expression specifying the repeat distance of the [``along_start``, ``along_end``] range along the cut.
        The range is repeated wherever :math:`p = along\_start + k*along\_repeat` is satisfied for any positive integer :math:`k`.

        **Default:** ``H`` for a vertical cut, ``W`` for a horizontal cut (i.e. no repetition)

    :opt_param along_incr:
        An expression specifying the increment between interdie wire instantiations along the cut within each [``along_start``, ``along_end``] range.

        **Default:** ``1`` (every switchblock location along the cut)

    Defines the interdie wiring between the two sides of the cut. Connectivity is defined using scatter-gather patterns. Starting at 'offset_start' from location of the cut and moving by 'offset_increment' until we reach the location of 'offset_end' away from the cut, 'num' scatter-gather patterns defined by 'sg_name' and 'sg_link' will be instantiated.
    Note that these offset points always define the starting point of the scatter-gather pattern's sg_link. offset_start, offset_end and offset_increment are integer values.

    The ``offset_*`` attributes select positions *across* the cut (perpendicular to it), while the ``along_*`` attributes (``along_start``, ``along_end``, ``along_repeat`` and ``along_incr``) select positions *along* the cut (parallel to it), in the same way a single axis of a ``<region>`` tag does.
    By default, interdie wires are instantiated at every switchblock location along the whole length of the cut.

    Multiple ``<interdie_wire>`` tags under the same cut are additive: where their locations overlap, the scatter-gather patterns of all of them are instantiated.

    Example:

    .. code-block:: xml

        <interposer_cut x="W/2">
            <!-- Baseline connectivity along the whole cut -->
            <interdie_wire sg_name="interposer_sg" sg_link="L3_link" offset_start="-2" offset_end="0" offset_increment="1" num="3"/>
            <!-- Additional connectivity in every 10th row, added on top of the baseline -->
            <interdie_wire sg_name="interposer_sg" sg_link="L3_link" offset_start="-2" offset_end="0" offset_increment="1" num="1"
                           along_start="0" along_end="0" along_repeat="10"/>
        </interposer_cut>

    .. figure:: scatter_gather_images/interposer_diagram.png
        
        An example of how specifying interposers in VTR works. Connections between the two sides of a cut are first severed after which the two sides are reconnected using scatter_gather patterns. In this example the length of the sg_link wire used is 3. Note that there are 'num' of each pattern at each switchblock location.

.. _arch_direct_cut:

.. arch:tag:: <direct_cut directs="string list" x="expr" y="expr" repeat="expr" along_start="expr" along_end="expr" along_repeat="expr"/>

    :req_param directs: Space-separated names of ``<direct>`` entries (their ``name`` attribute in the ``<directlist>``, see :ref:`direct_interconnect`) whose links this cut removes. Every name must match a ``<direct>``.
    :opt_param x: Position of a vertical cut line. Value is an expression (see :ref:`grid_expressions`) allowing the use of variables such as ``W`` and ``H`` for device width and height.
    :opt_param y: Position of a horizontal cut line. Value is an expression (see :ref:`grid_expressions`) allowing the use of variables such as ``W`` and ``H`` for device width and height.
    :opt_param repeat:
        Repeats the cut every ``repeat`` grid units: cuts are placed at :math:`p + k*repeat` for :math:`k = 0, 1, 2, ...` while they are inside the device. Value must be positive.

        **Default:** no repetition

    :opt_param along_start:
        First position (inclusive) along the cut line where the cut applies: a y-coordinate for an ``x`` cut, an x-coordinate for a ``y`` cut. This (along with ``along_end`` and ``along_repeat``) can be used to describe partial cut lines that span only a portion of the full device height or width.

        **Default:** ``0``

    :opt_param along_end:
        Last position (inclusive) along the cut line where the cut applies.

        **Default:** ``H-1`` for an ``x`` cut, ``W-1`` for a ``y`` cut

    :opt_param along_repeat:
        Repeats the [``along_start``, ``along_end``] range every ``along_repeat`` units along the line. Value must be positive.

        **Default:** no repetition

    .. note:: Exactly one of the ``x`` or ``y`` attributes must be specified.

    Removes the links of the listed ``<direct>`` connections that cross a grid line.
    This models dedicated chains (e.g., carry chains or DSP cascade chains) that stop at a boundary such as a clock-sector boundary, while the blocks on both sides keep their full functionality.
    Tiles, pins, general routing and all other directs are unaffected; a direct cut only ever removes links.
    This tag may appear inside ``<auto_layout>``, ``<fixed_layout>`` and ``<layer>`` as a grid location tag, like ``<interposer_cut>``.

    As for ``<interposer_cut>``, a cut at ``y = c`` lies between rows ``c`` and ``c + 1`` (and a cut at ``x = c`` between columns ``c`` and ``c + 1``), so valid positions are ``0 <= c <= H-2`` (``W-2``).
    A link of a direct from the driving tile rooted at ``(x, y)`` to the receiving tile rooted at ``(x + x_offset, y + y_offset)`` is removed if a cut listing that direct separates the two root locations, i.e. ``min(y, y + y_offset) <= c < max(y, y + y_offset)`` for a horizontal cut, and the cut applies at the driving tile's column ``x`` (``along_*``).
    Vertical cuts are analogous. Offsets larger than one are covered by the same rule.

    A cut line must not pass through a tile larger than 1x1 where it applies. Unlike interposer cuts, direct cuts are not moved automatically: such an architecture is reported as an error when the device grid is built.
    In an auto-sized layout, cut positions beyond the device are ignored.

    Placement must keep every placement macro (e.g. a carry chain) within an uncut span.
    A chain longer than the longest uncut span cannot be placed, and must be split during synthesis.

    Example: carry chains and DSP cascade chains that do not cross horizontal clock-sector boundaries every 40 rows:

    .. code-block:: xml

        <directlist>
          <direct name="carry"   from_pin="clb.cout"        to_pin="clb.cin"        x_offset="0" y_offset="-1" z_offset="0"/>
          <direct name="cascade" from_pin="dsp.cascade_out" to_pin="dsp.cascade_in" x_offset="0" y_offset="-4" z_offset="0"/>
        </directlist>

        <auto_layout aspect_ratio="1.0">
          ...
          <!-- boundaries between rows 40/41, 80/81, ... -->
          <direct_cut directs="carry cascade" y="40" repeat="40"/>
        </auto_layout>

.. _arch_device_info:

FPGA Device Information
-----------------------
The tags within the ``<device>`` tag are:

.. arch:tag:: <sizing R_minW_nmos="float" R_minW_pmos="float"/>

    :req_param R_minW_nmos:
        The resistance of minimum-width nmos transistor.
        This data is used only by the area model built into VPR.

    :req_param R_minW_pmos:
        The resistance of minimum-width pmos transistor.
        This data is used only by the area model built into VPR.

    :required: Yes

    Specifies parameters used by the area model built into VPR.


.. arch:tag:: <connection_block input_switch_name="string"/>

        .. figure:: ipin_diagram.*

            Input Pin Diagram.


    :req_param switch_name:
        Specifies the name of the ``<switch>`` in the ``<switchlist>`` used to connect routing tracks to block input pins (i.e. the input connection block switch).

    :required: Yes


.. arch:tag:: <area grid_logic_tile_area="float"/>

    :required: Yes

    Specifies the default area used by each 1x1 grid logic tile (in :term:`MWTAs<MWTA>`), *excluding routing*.

    Used for an area estimate of the amount of area taken by all the functional blocks.

    .. note:: This value can be overridden for specific ``<pb_type>`` s with the ``area`` attribute.


.. arch:tag:: <switch_block type="{wilton | subset | universal | custom}" fs="int"/>

    :req_param type: The type of switch block to use.
    :req_param fs: The value of :math:`F_s`


    :required: Yes

    This parameter controls the pattern of switches used to connect the (inter-cluster) routing segments. Three fairly simple patterns can be specified with a single keyword each, or more complex custom patterns can be specified.

    **Non-Custom Switch Blocks:**

    When using bidirectional segments, all the switch blocks have :math:`F_s` = 3 :cite:`brown_fpgas`.
    That is, whenever horizontal and vertical channels intersect, each wire segment can connect to three other wire segments.
    The exact topology of which wire segment connects to which can be one of three choices.
    The subset switch box is the planar or domain-based switch box used in the Xilinx 4000 FPGAs -- a wire segment in track 0 can only connect to other wire segments in track 0 and so on.
    The wilton switch box is described in :cite:`wilton_phd`, while the universal switch box is described in :cite:`chang_universal_switch_modules`.
    To see the topology of a switch box, simply hit the "Toggle RR" button when a completed routing is on screen in VPR.
    In general the wilton switch box is the best of these three topologies and leads to the most routable FPGAs.

    When using unidirectional segments, one can specify an :math:`F_s` that is any multiple of 3.
    We use a modified wilton switch block pattern regardless of the specified switch_block_type.
    For all segments that start/end at that switch block, we follow the wilton switch block pattern.
    For segments that pass through the switch block that can also turn there, we cannot use the wilton pattern because a unidirectional segment cannot be driven at an intermediate point, so we assign connections to starting segments following a round robin scheme (to balance mux size).

    .. note:: The round robin scheme is not tileable.

    **Custom Switch Blocks:**

    Specifying ``custom`` allows custom switch blocks to be described under the ``<switchblocklist>`` XML node, the format for which is described in :ref:`custom_switch_blocks`.
    If the switch block is specified as ``custom``, the ``fs`` field does not have to be specified, and will be ignored if present.

.. arch:tag:: <chan_width_distr>content</chan_width_distr>

    Content inside this tag is only used when VPR is in global routing mode.
    The contents of this tag are described in :ref:`global_routing_info`.

.. arch:tag:: <default_fc in_type="{frac|abs}" in_val="{int|float}" out_type="{frac|abs}" out_val="{int|float}"/>

    This defines the default Fc specification, if it is not specified within a ``<fc>`` tag inside a top-level complex block.
    The attributes have the same meaning as the :ref:`\<fc\> tag attributes <arch_fc>`.

.. arch:tag:: <opin_chanz_connectivity type="{per_side | per_block}"/>

    :req_param type:
        Specifies how Output Pins (OPINs) connect to CHANZ (inter-layer) nodes via switch blocks in 3D architectures.

        * ``per_side``: Each side's OPINs connect to the two Switch Blocks at the corners of that side.
        * ``per_block``: All OPINs from all four sides connect exclusively to the Top-Right Switch Block.

    :required: Required for architectures utilizing OPIN-to-CHANZ connectivity.

    Defines the connectivity pattern between the block output pins and the Z-direction routing channels.

    .. note::
        This tag must be defined in architectures where there is OPIN-CHANZ connectivity.
        If OPINs are not connected to CHANZ, or if the architecture is 2D, this tag does not impact the RR-graph generation.

.. _arch_switches:

Switches
--------
The tags within the ``<switchlist>`` tag specifies the switches used to connect wires and pins together.

.. arch:tag::
    <switch type="{mux|tristate|pass_gate|short|buffer}" name="string" R="float" Cin="float" Cout="float" Cinternal="float" Tdel="float" buf_size="{auto|float}" mux_trans_size="float", power_buf_size="int"/>

    Describes a switch in the routing architecture.

    **Example:**

    .. code-block:: xml

        <switch type="mux" name="my_awesome_mux" R="551" Cin=".77e-15" Cout="4e-15" Cinternal="5e-15" Tdel="58e-12" mux_trans_size="2.630740" buf_size="27.645901"/>


    :req_param type:

        The type of switch:

        * ``mux``: An isolating, configurable multiplexer

        * ``tristate``: An isolating, configurable tristate-able buffer

        * ``pass_gate``: A *non-isolating*, configurable pass gate

        * ``short``: A *non-isolating*, *non-configurable* electrical short (e.g. between two segments).

        * ``buffer``: An isolating, *non-configurable* non-tristate-able buffer (e.g. in-line along a segment).

        **Isolation**

        Isolating switches include a buffer which partition their input and output into separate DC-connected sub-circuits.
        This helps reduce RC wire delays.

        *Non-isolating* switch do **not** isolate their input and output, which can increase RC wire delays.

        **Configurablity**

        Configurable switches can be turned on/off at configuration time.

        *Non-configurable* switches can **not** be controlled at configuration time.
        These are typically used to model non-optional connections such as electrical shorts and in-line buffers.

    :req_param name: A unique name identifying the switch
    :req_param R: Resistance of the switch.
    :req_param Cin:  Input capacitance of the switch.

        .. note:: For ``short`` type switches, ``Cin`` may be omitted and defaults to ``0``.

    :req_param Cout:  Output capacitance of the switch.

        .. note:: For ``short`` type switches, ``Cout`` may be omitted and defaults to ``0``.

    :opt_param Cinternal: 
        Since multiplexers and tristate buffers are modeled as a       
        parallel stream of pass transistors feeding into a buffer,     
        we would expect an additional "internal capacitance" to arise when the    
        pass transistor is enabled and the signal must propagate to    
        the buffer. See diagram of one stream below:: 
        
            Pass Transistor                                          
                      |                                                   
                    -----                                                 
                    -----      Buffer                                     
                   |     |       |\                                       
             ------       -------| \--------                              
               |             |   | /    |                                 
             =====         ===== |/   =====                               
             =====         =====      =====                               
               |             |          |                                 
             Input C    Internal C    Output C                             
    
        .. note:: Only specify a value for multiplexers and/or tristate switches.

    :opt_param Tdel:

        Intrinsic delay through the switch.
        If this switch was driven by a zero resistance source, and drove a zero capacitance load, its delay would be: :math:`T_{del} + R \cdot C_{out}`.

        The ‘switch’ includes both the mux and buffer ``mux`` type switches.

        The ``Tdel`` attribute gives a single delay, which is used as both the minimum and maximum delay of the switch.
        To give separate minimum and maximum delays, use a ``<Tdel>`` tag with ``min`` and ``max`` instead (see below).

        .. note:: Required if no ``<Tdel>`` tags are specified

        .. note:: Cannot be specified together with ``<Tdel>`` tags.

        .. note:: A ``<switch>``'s resistance (``R``) and output capacitance (``Cout``) have no effect on delay when used for the input connection block, since VPR does not model the resistance/capacitance of block internal wires.

    :opt_param buf_size:

        Specifies the buffer size in minimum-width transistor area (:term`MWTA`) units.

        If set to ``auto``, sized automatically from the R value.
        This allows you to use timing models without R’s and C’s and still be able to measure area.

        .. note:: Required for all **isolating** switch types.

        **Default:** ``auto``

    :opt_param mux_trans_size:
        Specifies the size (in minimum width transistors) of each transistor in the two-level mux used by ``mux`` type switches.

        .. note:: Valid only for ``mux`` type switches.

    :opt_param power_buf_size: *Used for power estimation.* The size is the drive strength of the buffer, relative to a minimum-sized inverter.

    .. arch:tag:: <Tdel num_inputs="int" delay="float" min="float" max="float"/>

        Specifies the intrinsic delay of the switch as a child tag, instead of the ``Tdel`` attribute.
        This allows separate minimum and maximum delays, and delays that depend on the switch fan-in.

        A switch either has:

        * a single ``<Tdel>`` tag without ``num_inputs``, giving a fixed delay, or
        * one or more ``<Tdel>`` tags with ``num_inputs``, giving the delay for different values of switch fan-in.
          Delay is linearly extrapolated/interpolated for any unspecified fanins based on the two closest fanins.

        A ``<Tdel>`` tag without ``num_inputs`` cannot be mixed with other ``<Tdel>`` tags, and each ``num_inputs`` value can only be given once.

        :opt_param num_inputs:
            The number of switch inputs (fan-in) this delay applies to.
            If omitted, the delay is fixed (does not depend on the fan-in), and this must be the only ``<Tdel>`` tag of the switch.

        :opt_param delay:
            The intrinsic switch delay, used as both the minimum and maximum delay.

            .. note:: Cannot be specified together with ``min`` or ``max``.

        :opt_param min:
            The minimum intrinsic switch delay.
            Must be at least 0 and at most ``max``.

            .. note:: Must be specified together with ``max``.

        :opt_param max:
            The maximum intrinsic switch delay.

            .. note:: Must be specified together with ``min``.

        Either ``delay``, or both ``min`` and ``max``, must be given.
        To give a single delay, use ``delay``.

        The minimum delay only replaces the intrinsic delay: the switch resistance and capacitances (``R``, ``Cin``, ``Cout``, ``Cinternal``) are the same for the minimum and maximum delay.
        When the minimum and maximum delays are extrapolated to an unspecified fan-in, the minimum delay is limited to be at least 0 and at most the maximum delay.

        **Example:** Fan-in dependent delay

        .. code-block:: xml

            <switch type="mux" name="my_mux" R="522" Cin="3.1e-15" Cout="3e-15" Cinternal="5e-15" mux_trans_size="1.7" buf_size="23">
                <Tdel num_inputs="12" delay="8.00e-11"/>
                <Tdel num_inputs="15" delay="8.4e-11"/>
                <Tdel num_inputs="20" delay="9.4e-11"/>
            </switch>

        **Example:** Fixed minimum and maximum delay

        .. code-block:: xml

            <switch type="mux" name="my_mux" R="551" Cin=".77e-15" Cout="4e-15" mux_trans_size="2.63" buf_size="27.6">
                <Tdel min="56e-12" max="58e-12"/>
            </switch>

        **Example:** Fan-in dependent minimum and maximum delay

        .. code-block:: xml

            <switch type="mux" name="my_mux" R="522" Cin="3.1e-15" Cout="3e-15" Cinternal="5e-15" mux_trans_size="1.7" buf_size="23">
                <Tdel num_inputs="12" min="7.5e-11" max="8.0e-11"/>
                <Tdel num_inputs="15" min="7.9e-11" max="8.4e-11"/>
                <Tdel num_inputs="20" min="8.8e-11" max="9.4e-11"/>
            </switch>


.. _global_routing_info:

Global Routing Information
~~~~~~~~~~~~~~~~~~~~~~~~~~
If global routing is to be performed, channels in different directions and in different parts of the FPGA can be set to different relative widths.
This is specified in the content within the ``<chan_width_distr>`` tag.

.. note:: If detailed routing is to be performed, only uniform distributions may be used

.. arch:tag:: <x distr="{gaussian|uniform|pulse|delta}" peak="float" width=" float" xpeak=" float" dc=" float"/>

    :req_param distr: The channel width distribution function
    :req_param peak: The peak value of the distribution
    :opt_param width: The width of the distribution. Required for ``pulse`` and ``gaussian``.
    :opt_param xpeak: Peak location horizontally. Required for ``pulse``, ``gaussian`` and ``delta``.
    :opt_param dc: The DC level of the distribution. Required for ``pulse``, ``gaussian`` and ``delta``.

    Sets the distribution of tracks for the x-directed channels -- the channels that run horizontally.

    Most values are from 0 to 1.

    If uniform is specified, you simply specify one argument, peak.
    This value (by convention between 0 and 1) sets the width of the x-directed core channels relative to the y-directed channels and the channels between the pads and core.
    :numref:`fig_arch_channel_distribution` should clarify the specification of uniform (dashed line) and pulse (solid line) channel widths.
    The gaussian keyword takes the same four parameters as the pulse keyword, and they are all interpreted in exactly the same manner except that in the gaussian case width is the standard deviation of the function.

    .. _fig_arch_channel_distribution:

    .. figure:: channel_distribution.*

        Channel Distribution

    The delta function is used to specify a channel width distribution in which all the channels have the same width except one.
    The syntax is chan_width_x delta peak xpeak dc.
    Peak is the extra width of the single wide channel.
    Xpeak is between 0 and 1 and specifies the location within the FPGA of the extra-wide channel -- it is the fractional distance across the FPGA at which this extra-wide channel lies.
    Finally, dc specifies the width of all the other channels.
    For example, the statement chan_width_x delta 3 0.5 1 specifies that the horizontal channel in the middle of the FPGA is four times as wide as the other channels.

    Examples::

        <x distr="uniform" peak="1"/>
        <x distr="gaussian" width="0.5" peak="0.8" xpeak="0.6" dc="0.2"/>

.. arch:tag:: <y distr="{gaussian|uniform|pulse|delta}" peak=" float" width=" float" xpeak=" float" dc=" float"/>

    Sets the distribution of tracks for the y-directed channels.

    .. seealso:: <x distr>

.. _arch_tiles:

Physical Tiles
--------------

The content within the ``<tiles>`` describes the physical tiles available in the FPGA.
Each tile type is specified with the ``<tile>`` tag within the ``<tiles>`` tag.

Tile
~~~~
.. arch:tag:: <tile name="string" width="int" height="int" area="float"/>

    A tile refers to a placeable element within an FPGA architecture and describes its physical compositions on the grid.
    The following attributes are applicable to each tile.
    The only required one is the name of the tile.

    **Attributes:**

    :req_param name: The name of this tile.

        The name must be unique with respect to any other sibling ``<tile>`` tag.

    :opt_param width: The width of the block type in grid tiles

        **Default:** ``1``

    :opt_param height: The height of the block type in grid tiles

        **Default:** ``1``

    :opt_param area: The logic area (in :term:`MWTA`) of the block type

        **Default:** from the ``<area>`` tag

The following tags are common to all ``<tile>`` tags:


.. arch:tag:: <sub_tile name="string" capacity="{int}">

    .. seealso:: For a tutorial on describing the usage of sub tiles for ``heterogeneous tiles`` (tiles which support multiple instances of the same or different :ref:`arch_complex_blocks`) definition see :ref:`heterogeneous_tiles_tutorial`.

    Describes one or many sub tiles corresponding to the physical tile.
    Each sub tile is identifies a set of one or more stack location on a specific x, y grid location.

    **Attributes:**

    :req_param name: The name of this sub tile.

        The name must be unique with respect to any other sibling ``<sub_tile>`` tag.

    :opt_param capacity: The number of instances of this block type at each grid location.

        **Default:** ``1``

        For example:

        .. code-block:: xml

            <sub_tile name="IO" capacity="2"/>
                ...
            </sub_tile>

        specifies there are two instances of the block type ``IO`` at each of its grid locations.

    .. note:: It is mandatory to have at least one sub tile definition for each physical tile.

    .. arch:tag:: <input name="string" num_pins="int" equivalent="{none|full}" is_non_clock_global="{true|false}"/>

        Defines an input port.
        Multiple input ports are described using multiple ``<input>`` tags.

        :req_param name: Name of the input port.
        :req_param num_pins: Number of pins the input port has.

        :opt_param equivalent:

            Describes if the pins of the port are logically equivalent.
            Input logical equivalence means that the pin order can be swapped without changing functionality.
            For example, an AND gate has logically equivalent inputs because you can swap the order of the inputs and it’s still correct; an adder, on the otherhand, is not logically equivalent because if you swap the MSB with the LSB, the results are completely wrong.
            LUTs are also considered logically equivalent since the logic function (LUT mask) can be rotated to account for pin swapping.

            * ``none``: No input pins are logically equivalent.

                Input pins can not be swapped by the router. (Generates a unique SINK rr-node for each block input port pin.)

            * ``full``: All input pins are considered logically equivalent (e.g. due to logical equivalence or a full-crossbar within the cluster).

                All input pins can be swapped without limitation by the router. (Generates a single SINK rr-node shared by all input port pins.)

            **default:** ``none``

        :opt_param is_non_clock_global:

            .. note:: Applies only to top-level pb_type.

            Describes if this input pin is a global signal that is not a clock.
            Very useful for signals such as FPGA-wide asynchronous resets.
            These signals have their own dedicated routing channels and so should not use the general interconnect fabric on the FPGA.


    .. arch:tag:: <output name="string" num_pins="int" equivalent="{none|full|instance}"/>

        Defines an output port.
        Multiple output ports are described using multiple ``<output>`` tags

        :req_param name: Name of the output port.
        :req_param num_pins: Number of pins the output port has.

        :opt_param equivalent:

            Describes if the pins of the output port are logically equivalent:

            * ``none``: No output pins are logically equivalent.

                Output pins can not be swapped by the router. (Generates a unique SRC rr-node for each block output port pin.)

            * ``full``: All output pins are considered logically equivalent.

                All output pins can be swapped without limitation by the router. For example, this option would be appropriate to model an output port which has a full crossbar between it and the logic within the block that drives it. (Generates a single SRC rr-node shared by all output port pins.)

            * ``instance``: Models that sub-instances within a block (e.g. LUTs/BLEs) can be swapped to achieve a limited form of output pin logical equivalence.

                Like ``full``, this generates a single SRC rr-node shared by all output port pins. However, each net originating from this source can use only one output pin from the equivalence group. This can be useful in modeling more complex forms of equivalence in which you can swap which BLE implements which function to gain access to different inputs.

                .. warning:: When using ``instance`` equivalence you must be careful to ensure output swapping would not make the cluster internal routing (previously computed by the clusterer) illegal; the tool does not update the cluster internal routing due to output pin swapping.

            **Default:** ``none``


    .. arch:tag:: <clock name="string" num_pins="int" equivalent="{none|full}"/>

        Describes a clock port.
        Multiple clock ports are described using multiple ``<clock>`` tags.
        *See above descriptions on inputs*

    .. arch:tag:: <equivalent_sites>

        .. seealso:: For a step-by-step walkthrough on describing equivalent sites see :ref:`equivalent_sites_tutorial`.

        Describes the Complex Blocks that can be placed within a tile.
        Each physical tile can comprehend a number from 1 to N of possible Complex Blocks, or ``sites``.
        A ``site`` corresponds to a top-level Complex Block that must be placeable in at least 1 physical tile locations.

        .. arch:tag:: <site pb_type="string" pin_mapping="string"/>

        :req_param pb_type: Name of the corresponding pb_type.

        :opt_param pin_mapping: Specifies whether the pin mapping between physical tile and logical pb_type:

                * ``direct``: the pin mapping does not need to be specified as the tile pin definition is equal to the corresponding pb_type one;
                * ``custom``: the pin mapping is user-defined.


                **Default:** ``direct``

            **Example: Equivalent Sites**

            .. code-block:: xml

                <equivalent_sites>
                    <site pb_type="MLAB_SITE" pin_mapping="direct"/>
                </equivalent_sites>

            .. arch:tag:: <direct from="string" to="string">

                Describes the mapping of a physical tile's port on the logical block's (pb_type) port.
                ``direct`` is an option sub-tag of ``site``.

                .. note:: This tag is needed only if the pin_mapping of the ``site`` is defined as ``custom``

                Attributes:
                    - ``from`` is relative to the physical tile pins
                    - ``to`` is relative to the logical block pins

                    .. code-block:: xml

                        <direct from="MLAB_TILE.CX" to="MLAB_SITE.BX"/>


    .. arch:tag:: <fc in_type="{frac|abs}" in_val="{int|float}" out_type="{frac|abs}" out_val="{int|float}">

        :req_param in_type:
            Indicates how the :math:`F_c` values for input pins should be interpreted.

            ``frac``: The fraction of tracks of each wire/segment type.

            ``abs``: The absolute number of tracks of each wire/segment type.

        :req_param in_val:
            Fraction or absolute number of tracks to which each input pin is connected.

        :req_param out_type:
            Indicates how the :math:`F_c` values for output pins should be interpreted.

            ``frac``: The fraction of tracks of each wire/segment type.

            ``abs``: The absolute number of tracks of each wire/segment type.

        :req_param out_val:
            Fraction or absolute number of wires/segments to which each output pin connects.


        Sets the number of tracks/wires to which each logic block pin connects in each channel bordering the pin.

        The :math:`F_c` value :cite:`brown_fpgas` is interpreted as applying to each wire/segment type *individually* (see example).

        When generating the FPGA routing architecture VPR will try to make 'good' choices about how pins and wires interconnect; for more details on the criteria and methods used see :cite:`betz_automatic_generation_of_fpga_routing`.


        .. note:: If ``<fc>`` is not specified for a complex block, the architecture's ``<default_fc>`` is used.

        .. note:: For unidirection routing architectures absolute :math:`F_c` values must be a multiple of 2.

        **Example:**

        Consider a routing architecture with 200 length 4 (L4) wires and 50 length 16 (L16) wires per channel, and the following Fc specification:

        .. code-block:: xml

            <fc in_type="frac" in_val="0.1" out_type="abs" out_val="25">

        The above specifies that each:

        * input pin connects to 20 L4 tracks (10% of the 200 L4s) and 5 L16 tracks (10% of the 50 L16s), and

        * output pin connects to 25 L4 tracks and 25 L16 tracks.



        **Overriding Values:**

        .. arch:tag:: <fc_override fc_type="{frac|abs}" fc_val="{int|float}", port_name="{string}" segment_name="{string}">

            Allows :math:`F_c` values to be overridden on a port or wire/segment type basis.

            :req_param fc_type:
                Indicates how the override :math:`F_c` value should be interpreted.

                ``frac``: The fraction of tracks of each wire/segment type.

                ``abs``: The absolute number of tracks of each wire/segment type.

            :req_param fc_val:
                Fraction or absolute number of tracks in a channel.

            :opt_param port_name:
                The name of the port to which this override applies.
                If left unspecified this override applies to all ports.

            :opt_param segment_name:
                The name of the segment (defined under ``<segmentlist>``) to which this override applies.
                If left unspecified this override applies to all segments.

            .. note:: At least one of ``port_name`` or ``segment_name`` must be specified.


            **Port Override Example: Carry Chains**

            If you have complex block pins that do not connect to general interconnect (eg. carry chains), you would use the ``<fc_override>`` tag, within the ``<fc>`` tag, to specify them:

            .. code-block:: xml

                <fc_override fc_type="frac" fc_val="0" port_name="cin"/>
                <fc_override fc_type="frac" fc_val="0" port_name="cout"/>

            Where the attribute ``port_name`` is the name of the pin (``cin`` and ``cout`` in this example).


            **Segment Override Example:**

            It is also possible to specify per ``<segment>`` (i.e. routing wire) overrides:

            .. code-block:: xml

                <fc_override fc_type="frac" fc_val="0.1" segment_name="L4"/>

            Where the above would cause all pins (both inputs and outputs) to use a fractional :math:`F_c` of ``0.1`` when connecting to segments of type ``L4``.

            **Combined Port and Segment Override Example:**

            The ``port_name`` and ``segment_name`` attributes can be used together.
            For example:

            .. code-block:: xml

                <fc_override fc_type="frac" fc_val="0.1" port_name="my_input" segment_name="L4"/>
                <fc_override fc_type="frac" fc_val="0.2" port_name="my_output" segment_name="L4"/>

            specifies that port ``my_input`` use a fractional :math:`F_c` of ``0.1`` when connecting to segments of type ``L4``, while the port ``my_output`` uses a fractional :math:`F_c` of ``0.2`` when connecting to segments of type ``L4``.
            All other port/segment combinations would use the default :math:`F_c` values.

    .. arch:tag:: <pinlocations pattern="{spread|perimeter|spread_inputs_perimeter_outputs|custom}">

        :req_param pattern:
            * ``spread`` denotes that the pins are to be spread evenly on all sides of the complex block.

                .. note:: *Includes* internal sides of blocks with width > 1 and/or height > 1.

            * ``perimeter`` denotes that the pins are to be spread evenly on perimeter sides of the complex block.

                .. note:: *Excludes* the internal sides of blocks with width > 1 and/or height > 1.

            * ``spread_inputs_perimeter_outputs`` denotes that input pins are to be spread on all sides of the complex block, but output pins are to be spread only on perimeter sides of the block.

                .. note:: This is useful for ensuring outputs do not connect to wires which fly-over a width > 1 and height > 1 block (e.g. if using ``short`` or ``buffer`` connections instead of a fully configurable switch block within the block).

            * ``custom`` allows the architect to specify specifically where the pins are to be placed using ``<loc>`` tags.

        Describes the locations where the input, output, and clock pins are distributed in a complex logic block.

        .. arch:tag:: <loc side="{left|right|bottom|top}" xoffset="int" yoffset="int">name_of_complex_logic_block.port_name[int:int] ... </loc>

            .. note:: ``...`` represents repeat as needed. Do not put ``...`` in the architecture file.

            :req_param side: Specifies which of the four sides of a grid location the pins in the contents are located.

            :opt_param xoffset:
                Specifies the horizontal offset (in grid units) from block origin (bottom left corner).
                The offset value must be less than the width of the block.

                **Default:** ``0``

            :opt_param yoffset:
                Specifies the vertical offset (in grid units) from block origin (bottom left corner).
                The offset value must be less than the height of the block.

                **Default:** ``0``

            If the subtile capacity is greater than 1, you can specify the capacity range when defining the pin locations. For example:

            .. code-block:: xml

                <sub_tile name="io_bottom" capacity="6">
                    <equivalent_sites>
                        <site pb_type="io"/>
                    </equivalent_sites>
                    <input name="outpad" num_pins="1"/>
                    <output name="inpad" num_pins="1"/>
                    <fc in_type="frac" in_val="0.15" out_type="frac" out_val="0.10"/>
                    <pinlocations pattern="custom">
                        <loc side="top">io_bottom[0:1].outpad io_bottom[0:3].inpad io_bottom[2:5].outpad io_bottom[4:5].inpad</loc>
                    </pinlocations>
                </sub_tile>
            
            If no capacity range is specified, it is assumed that the location applies to all capacity instances.

        Physical equivalence for a pin is specified by listing a pin more than once for different locations.
        For example, a LUT whose output can exit from the top and bottom of a block will have its output pin specified twice: once for the top and once for the bottom.

        A ``<loc>`` tag may have empty content (no pin strings), which indicates that no pins are located on that side at the specified offset.
        This is useful when explicitly marking a side as having no pins, for example in heterogeneous tiles where some sides are intentionally left unconnected.

        .. note:: If the ``<pinlocations>`` tag is missing, a ``spread`` pattern is assumed.

.. arch:tag:: <switchblock_locations pattern="{external_full_internal_straight|all|external|internal|none|custom}" internal_switch="string">

    Describes where global routing switchblocks are created in relation to the complex block.

    .. note:: If the ``<switchblock_locations>`` tag is left unspecified the default pattern is assumed.

    :opt_param pattern:

        * ``external_full_internal_straight``: creates *full* switchblocks outside and *straight* switchblocks inside the complex block

        * ``all``: creates switchblocks wherever routing channels cross

        * ``external``: creates switchblocks wherever routing channels cross *outside* the complex block

        * ``internal``: creates switchblocks wherever routing channels cross *inside* the complex block

        * ``none``: denotes that no switchblocks are created for the complex block

        * ``custom``: allows the architect to specify custom switchblock locations and types using ``<sb_loc>`` tags

        **Default:** ``external_full_internal_straight``


    .. _fig_sb_locations:

    .. figure:: sb_locations.*

        Switchblock Location Patterns for a width = 2, height = 3 complex block

    :opt_param internal_switch:

        The name of a switch (from ``<switchlist>``) which should be used for internal switch blocks.

        **Default:** The default switch for the wire ``<segment>``

        .. note:: This is typically used to specify that internal wire segments are electrically shorted together using a ``short`` type ``<switch>``.


    **Example: Electrically Shorted Internal Straight Connections**

    In some architectures there are no switch blocks located 'within' a block, and the wires crossing over the block are instead electrcially shorted to their 'straight-through' connections.

    To model this we first define a special ``short`` type switch to electrically short such segments together:

    .. code-block:: xml

        <switchlist>
            <switch type="short" name="electrical_short" R="0" Cin="0" Tdel="0"/>
        </switchlist>

    Next, we use the pre-defined ``external_full_internal_straight`` pattern, and that such connections should use our ``electrical_short`` switch.

    .. code-block:: xml

        <switchblock_locations pattern="external_full_internal_straight" internal_switch="electrical_short"/>



    .. arch:tag:: <sb_loc type="{full|straight|turns|horizontal|vertical|horizontal_short|vertical_short|straight_short|none}" xoffset="int" yoffset="int", switch_override="string">

        Specifies the type of switchblock to create at a particular location relative to a complex block for the ``custom`` switchblock location pattern.

        :req_param type:
            Specifies the type of switchblock to be created at this location:

            * ``full``: denotes that a full switchblock will be created (i.e. both ``straight`` and ``turns``)
            * ``straight``: denotes that a switchblock with only straight connections will be created (i.e. no ``turns``)
            * ``turns``: denotes that a switchblock with only turning connections will be created (i.e. no ``straight``)
            * ``horizontal``: denotes that a switchblock with only horizontal straight connections will be created (i.e. CHANX to CHANX only)
            * ``vertical``: denotes that a switchblock with only vertical straight connections will be created (i.e. CHANY to CHANY only)
            * ``horizontal_short``: like ``horizontal``, but connects only wires with the same track number (ptc) using the delayless switch
            * ``vertical_short``: like ``vertical``, but connects only wires with the same track number (ptc) using the delayless switch
            * ``straight_short``: like ``straight``, but connects only wires with the same track number (ptc) using the delayless switch
            * ``none``: denotes that no switchblock will be created

            **Default:** ``full``

            .. note:: The ``*_short`` types are only supported for uni-directional routing graphs. They are typically used to model electrical shorts at locations such as TSV holes in 3D architectures, where wires cross the TSV hole straight-through.

            .. figure:: sb_types.*

                Switchblock Types


        :opt_param xoffset:
            Specifies the horizontal offset (in grid units) from block origin (bottom left corner).
            The offset value must be less than the width of the block.

            **Default:** ``0``

        :opt_param yoffset:
            Specifies the vertical offset (in grid units) from block origin (bottom left corner).
            The offset value must be less than the height of the block.

            **Default:** ``0``

        :opt_param switch_override:
            The name of a switch (from ``<switchlist>``) which should be used to construct the switch block at this location.

            **Default:** The default switch for the wire ``<segment>``

        .. note:: The switchblock associated with a grid tile is located to the top-right of the grid tile


        **Example: Custom Description of Electrically Shorted Internal Straight Connections**

        If we assume a width=2, height=3 block (e.g. :numref:`fig_sb_locations`), we can use a custom pattern to specify an architecture equivalent to the 'Electrically Shorted Internal Straight Connections' example:

        .. code-block:: xml

            <switchblock_locations pattern="custom">
                <!-- Internal: using straight electrical shorts -->
                <sb_loc type="straight" xoffset="0" yoffset="0" switch_override="electrical_short">
                <sb_loc type="straight" xoffset="0" yoffset="1" switch_override="electrical_short">

                <!-- External: using default switches -->
                <sb_loc type="full" xoffset="0" yoffset="2"> <!-- Top edge -->
                <sb_loc type="full" xoffset="1" yoffset="0"> <!-- Right edge -->
                <sb_loc type="full" xoffset="1" yoffset="1"> <!-- Right edge -->
                <sb_loc type="full" xoffset="1" yoffset="2"> <!-- Top Right -->
            </switchblock_locations>

.. _arch_complex_blocks:

Complex Blocks
--------------

.. seealso:: For a step-by-step walkthrough on building a complex block see :ref:`arch_tutorial`.

The content within the ``<complexblocklist>`` describes the complex blocks found within the FPGA.
Each type of complex block is specified with a top-level ``<pb_type>`` tag within the ``<complexblocklist>`` tag.

PB Type
~~~~~~~
.. arch:tag:: <pb_type name="string" num_pb="int" blif_model="string"/>

    Specifies a top-level complex block, or a complex block's internal components (sub-blocks).
    Which attributes are applicable depends on where the ``<pb_type>`` tag falls within the hierarchy:

    * Top Level: A child of the ``<complexblocklist>``
    * Intermediate: A child of another ``<pb_type>``
    * Primitive/Leaf: Contains no ``<pb_type>`` children

    For example:

    .. code-block:: xml

        <complexblocklist>
            <pb_type name="CLB"/> <!-- Top level -->
                ...
                <pb_type name="ble"/> <!-- Intermediate -->
                    ...
                    <pb_type name="lut"/> <!-- Primitive -->
                        ...
                    </pb_type>
                    <pb_type name="ff"/> <!-- Primitive -->
                        ...
                    </pb_type>
                    ...
                </pb_type>
                ...
            </pb_type>
            ...
        </complexblocklist>

    .. note: Intermediate pb_types can contain other intermediate or primitive pb_types so arbitrary hierarchies can be specified.

    **General:**

    :req_param name: The name of this pb_type.

        The name must be unique with respect to any parent, sibling, or child ``<pb_type>``.


    **Top-level, Intermediate or Primitive:**

    :opt_param num_pb: The number of instances of this pb_type at the current hierarchy level.

        **Default:** ``1``

        For example:

        .. code-block:: xml

            <pb_type name="CLB">
                ...
                <pb_type name="ble" num_pb="10"/>
                   ...
                </pb_type>
                ...
            </pb_type>

        would specify that the pb_type ``CLB`` contains 10 instances of the ``ble`` pb_type.

    **Top-level Only:**

    :opt_param combine_pack_patterns: Generates combined pack patterns for this block from patterns that share a primitive and satisfy the rules below.

        **Default:** ``false``

        See *Combining pack patterns* under the ``<pack_pattern>`` tag.

    **Primitive Only:**

    :req_param blif_model: Specifies the netlist primitive which can be implemented by this pb_type.

        Accepted values:

        * ``.input``: A BLIF netlist input

        * ``.output``: A BLIF netlist output

        * ``.names``: A BLIF .names (LUT) primitive

        * ``.latch``: A BLIF .latch (DFF) primitive

        * ``.subckt <custom_type>``: A user defined black-box primitive.

        For example:

        .. code-block:: xml

            <pb_type name="my_adder" blif_model=".subckt adder"/>
               ...
            </pb_type>

        would specify that the pb_type ``my_adder`` can implement a black-box BLIF primitive named ``adder``.

        .. note:: The input/output/clock ports for primitive pb_types must match the ports specified in the ``<models>`` section.

    :opt_param class: Specifies that this primitive is of a specialized type which should be treated specially.

        .. seealso:: :ref:`arch_classes` for more details.

The following tags are common to all <pb_type> tags:

.. arch:tag:: <input name="string" num_pins="int" equivalent="{none|full}" is_non_clock_global="{true|false}"/>

    Defines an input port.
    Multiple input ports are described using multiple ``<input>`` tags.

    :req_param name: Name of the input port.
    :req_param num_pins: Number of pins the input port has.

    :opt_param equivalent:

        .. note:: Applies only to top-level pb_type.

        Describes if the pins of the port are logically equivalent.
        Input logical equivalence means that the pin order can be swapped without changing functionality.
        For example, an AND gate has logically equivalent inputs because you can swap the order of the inputs and it’s still correct; an adder, on the otherhand, is not logically equivalent because if you swap the MSB with the LSB, the results are completely wrong.
        LUTs are also considered logically equivalent since the logic function (LUT mask) can be rotated to account for pin swapping.

        * ``none``: No input pins are logically equivalent.

            Input pins can not be swapped by the router. (Generates a unique SINK rr-node for each block input port pin.)

        * ``full``: All input pins are considered logically equivalent (e.g. due to logical equivalence or a full-crossbar within the cluster).

            All input pins can be swapped without limitation by the router. (Generates a single SINK rr-node shared by all input port pins.)

        **default:** ``none``

    :opt_param is_non_clock_global:

        .. note:: Applies only to top-level pb_type.

        Describes if this input pin is a global signal that is not a clock.
        Very useful for signals such as FPGA-wide asynchronous resets.
        These signals have their own dedicated routing channels and so should not use the general interconnect fabric on the FPGA.


.. arch:tag:: <output name="string" num_pins="int" equivalent="{none|full|instance}"/>

    Defines an output port.
    Multiple output ports are described using multiple ``<output>`` tags

    :req_param name: Name of the output port.
    :req_param num_pins: Number of pins the output port has.

    :opt_param equivalent:

        .. note:: Applies only to top-level pb_type.

        Describes if the pins of the output port are logically equivalent:

        * ``none``: No output pins are logically equivalent.

            Output pins can not be swapped by the router. (Generates a unique SRC rr-node for each block output port pin.)

        * ``full``: All output pins are considered logically equivalent.

            All output pins can be swapped without limitation by the router. For example, this option would be appropriate to model an output port which has a full crossbar between it and the logic within the block that drives it. (Generates a single SRC rr-node shared by all output port pins.)

        * ``instance``: Models that sub-instances within a block (e.g. LUTs/BLEs) can be swapped to achieve a limited form of output pin logical equivalence.

            Like ``full``, this generates a single SRC rr-node shared by all output port pins. However, each net originating from this source can use only one output pin from the equivalence group. This can be useful in modeling more complex forms of equivalence in which you can swap which BLE implements which function to gain access to different inputs.

            .. warning:: When using ``instance`` equivalence you must be careful to ensure output swapping would not make the cluster internal routing (previously computed by the clusterer) illegal; the tool does not update the cluster internal routing due to output pin swapping.

        **Default:** ``none``


.. arch:tag:: <clock name="string" num_pins="int" equivalent="{none|full}"/>

    Describes a clock port.
    Multiple clock ports are described using multiple ``<clock>`` tags.
    *See above descriptions on inputs*

.. arch:tag:: <mode name="string" disable_packing="bool">

    :req_param name:
        Name for this mode.
        Must be unique compared to other modes.

    Specifies a mode of operation for the ``<pb_type>``.
    Each child mode tag denotes a different mode of operation for the ``<pb_type>``.
    Each mode tag may contain other ``<pb_type>`` and ``<interconnect>`` tags.

    .. note:: Modes within the same parent ``<pb_type>`` are mutually exclusive.

    .. note:: If a ``<pb_type>`` has only one mode of operation the mode tag can be omitted.

    :opt_param disable_packing:
        Specify if a mode is disabled or not for VPR packer.
        When a mode is defined to be disabled for packing (``disable_packing="true"``), packer will not map any logic to the mode.
        This optional syntax aims to help debugging of multi-mode ``<pb_type>`` so that users can spot bugs in their XML definition quickly. 
        By default, it is set to ``false``.

    .. note:: When a mode is specified to be disabled for packing, its child ``<pb_type>`` and the ``<mode>`` of child ``<pb_type>`` will be considered as disabled for packing automatically. There is no need to specify ``disable_packing`` for every ``<mode>`` in the tree of ``<pb_type>``.

    .. warning:: This is a power-user debugging option. See :ref:`multi_mode_logic_block_tutorial` for a detailed how-to-use.

    For example:

    .. code-block:: xml

        <!--A fracturable 6-input LUT-->
        <pb_type name="lut">
            ...
            <mode name="lut6">
                <!--Can be used as a single 6-LUT-->
                <pb_type name="lut6" num_pb="1">
                    ...
                </pb_type>
                ...
            </mode>
            ...
            <mode name="lut5x2">
                <!--Or as two 5-LUTs-->
                <pb_type name="lut5" num_pb="2">
                    ...
                </pb_type>
                ...
            </mode>
        </pb_type>

    specifies the ``lut`` pb_type can be used as either a single 6-input LUT, or as two 5-input LUTs (but not both).

Interconnect
~~~~~~~~~~~~

As mentioned earlier, the mode tag contains ``<pb_type>`` tags and an ``<interconnect>`` tag.
The following describes the tags that are accepted in the ``<interconnect>`` tag.

.. arch:tag:: <complete name="string" input="string" output="string"/>

    :req_param name: Identifier for the interconnect.
    :req_param input: Pins that are inputs to this interconnect.
    :req_param output: Pins that are outputs of this interconnect.

    Describes a fully connected crossbar.
    Any pin in the inputs can connect to any pin at the output.

    **Example:**

    .. code-block:: xml

        <complete input="Top.in" output="Child.in"/>

    .. figure:: complete_example.*

        Complete interconnect example.

.. arch:tag:: <direct name="string" input="string" output="string"/>

    :req_param name: Identifier for the interconnect.
    :req_param input: Pins that are inputs to this interconnect.
    :req_param output: Pins that are outputs of this interconnect.

    Describes a 1-to-1 mapping between input pins and output pins.

    **Example:**

    .. code-block:: xml

        <direct input="Top.in[2:1]" output="Child[1].in"/>

    .. figure:: direct_example.*

        Direct interconnect example.

.. arch:tag:: <mux name="string" input="string" output="string" bus="{true|false}"/>

    :req_param name: Identifier for the interconnect.
    :req_param input: Pins that are inputs to this interconnect. Different data lines are separated by a space.
    :req_param output: Pins that are outputs of this interconnect.
    :opt_param bus: Whether this mux selects between multi-bit (bus) data lines.

        When ``true``, each data line may be a multi-bit bus and the bit width of every mux input must match the bit width of the mux output.

        When ``false`` (the default), every data line and the output must be a single pin.

    **Example:**

    .. code-block:: xml

        <mux input="Top.A Top.B" output="Child.in"/>

    .. figure:: mux_example.*

        Mux interconnect example.

    **Bus-based example:**

    With ``bus="true"`` each data line may be a multi-bit bus. Every input data
    line and the output must have the same bit width. In the example below the
    27-bit buses ``one_mult_27x27.a`` and ``one_mult_27x27.b`` are the two data
    lines selected onto the 27-bit output ``mult_27x27.a``:

    .. code-block:: xml

        <mux name="a2a" input="one_mult_27x27.a one_mult_27x27.b" output="mult_27x27.a" bus="true"/>

    A data line may also be a bit-slice of a wider port, or a concatenation of
    pins using ``{...}``; in every case the width of each data line must match
    the output width. Here each data line is a 27-bit slice of the 54-bit
    ``mult_27.datain`` bus:

    .. code-block:: xml

        <mux name="datain2a" input="mult_27.datain[26:0] mult_27.datain[53:27]" output="one_mult_27x27.a" bus="true"/>

    .. note::

        VPR expands a ``bus="true"`` mux into one single-bit mux per output bit.
        All bits share one hardware select and must use the same input data line.
        Flat routing (:option:`--flat_routing` ``on``) enforces this constraint.

        Packing does not yet enforce the shared select, so the packed netlist
        (``.net``) may use multiple input data lines for a bus mux. Flat routing
        reroutes these connections and writes the result to ``.net.post_routing``.



A ``<complete>``, ``<direct>``, or ``<mux>`` tag may take one or more additional, optional, ``<pack_pattern>`` tags that are used to describe *molecules*.
A pack pattern is a power user feature directing that the CAD tool should group certain netlist atoms (eg. LUTs, FFs, carry chains) together during the CAD flow.
This allows the architect to help the CAD tool recognize structures that have limited flexibility so that netlist atoms that fit those structures be kept together as though they are one unit.
This tag impacts the CAD tool only, there is no architectural impact from defining molecules.

.. arch:tag:: <pack_pattern name="string" in_port="string" out_port="string" allow_multi_fanout="bool"/>

    .. warning:: This is a power user option. Unless you know why you need it, you probably shouldn't specify it.

    :req_param name: The name of the pattern.
    :req_param in_port: The input pins of the edges for this pattern.
    :req_param out_port: Which output pins of the edges for this pattern.
    :opt_param allow_multi_fanout:

        Controls whether a molecule can still be formed over this pattern connection when the netlist signal carrying it also drives other logic.

        By default (``false``), the packer only matches this connection if the net driving it has exactly one sink, i.e. the signal goes straight from the source primitive to the destination primitive and nowhere else.
        If the net fans out to additional sinks, the molecule is cut at this connection.

        When set to ``true``, the packer will match this connection even if the net drives multiple sinks: the sink that fits the pattern becomes part of the molecule, and the remaining sinks are routed normally outside of it.
        Only set this on connections where the architecture actually provides a path for that extra fanout to leave the pattern (see *Multi-fanout connections* below).

        **Default:** ``false``

    This tag gives a hint to the CAD tool that certain architectural structures should stay together during packing.
    The tag labels interconnect edges with a pack pattern name.
    All primitives connected by the same pack pattern name become a single pack pattern.
    Any group of atoms in the user netlist that matches a pack pattern are grouped together by VPR to form a molecule.
    Molecules are kept together as one unit in VPR.
    This is useful because it allows the architect to help the CAD tool assign atoms to complex logic blocks that have interconnect with very limited flexibility.
    Examples of architectural structures where pack patterns are appropriate include: optionally registered inputs/outputs, carry chains, multiply-add blocks, etc.

    There is a priority order when VPR groups molecules.
    Pack patterns with more primitives take priority over pack patterns with less primitives.
    In the event that the number of primitives is the same, the pack pattern with less inputs takes priority over pack patterns with more inputs.

    **Multi-fanout connections:**

    By default, the prepacker assumes each pack pattern connection is point-to-point: if the netlist net implementing a connection fans out to more than one sink, no molecule is formed over that connection.
    This is a conservative assumption — a net with extra fanout may not be routable through the dedicated intra-block interconnect the pattern describes, since the other sinks also need to be reached.

    If the architecture can absorb the extra fanout (e.g., the block provides paths from the pattern connection to general routing), the architect can mark the ``<pack_pattern>`` annotation with ``allow_multi_fanout="true"``.
    The prepacker will then form molecules over this connection even when its net drives multiple sinks; among the sinks, the one matching the pattern's destination primitive continues the molecule, and the remaining sinks are left to be routed outside the pattern.

    Note that the attribute is written on individual interconnect edges, but its effect is defined at the level of a *primitive-to-primitive connection*.
    Such a connection may pass through several interconnect edges when the two primitives are not directly wired together (e.g., the signal traverses intermediate modes or levels of the pb_type hierarchy).
    The architect does not need to annotate every edge along that path: if any annotated edge on the connection's path is marked ``allow_multi_fanout="true"``, the entire primitive-to-primitive connection allows multi-fanout.

    .. note::

        If several sinks match the pattern's destination primitive, only one joins the molecule.
        For example, with a ``LUT -> FF`` pack pattern and a LUT driving two FFs, the prepacker picks the last matching FF added to the netlist to form the molecule; the other FF is packed as a separate atom.

    For example, in a carry chain where each adder's ``cout`` may also feed look-ahead logic in addition to the next adder's ``cin``, marking the chain's ``cout`` link keeps chain molecules together despite the extra fanout:

    .. code-block:: xml

        <direct name="carry_out" input="adder.cout" output="arithmetic.cout">
          <pack_pattern name="chain" in_port="adder.cout" out_port="arithmetic.cout" allow_multi_fanout="true"/>
        </direct>

    **Special Case:**

    To specify carry chains, we use a special case of a pack pattern.
    If a pack pattern has exactly one connection to a logic block input pin and exactly one connection to a logic block output pin, then that pack pattern takes on special properties.
    The prepacker will assume that this pack pattern represents a structure that spans multiple logic blocks using the logic block input/output pins as connection points.
    For example, lets assume that a logic block has two, 1-bit adders with a carry chain that links adjacent logic blocks.
    The architect would specify those two adders as a pack pattern with links to the logic block cin and cout pins.
    Lets assume the netlist has a group of 1-bit adder atoms chained together to form a 5-bit adder.
    VPR will break that 5-bit adder into 3 molecules: two 2-bit adders and one 1-bit adder connected in order by a the carry links.

    **Combining pack patterns:**

    A netlist atom can only be part of one molecule.
    If two separate pack patterns both contain a multiplier, the first matching pattern claims the multiplier atom.
    The second pattern cannot then add its registers to the same molecule.
    For example, with one pattern for registers on input port ``a`` and another for registers on input port ``b``, only one register bank joins the multiplier's molecule.
    Grouping both banks with the multiplier requires a third pattern that includes both ports.
    Each additional optional part requires more combinations to cover the possible netlists.

    Setting ``combine_pack_patterns="true"`` on the block's top-level ``<pb_type>`` makes VPR generate the combined patterns.
    VPR adds each combined name to the edges of its member patterns, as if the architect had written the extra annotations:

    .. code-block:: xml

        <pb_type name="mult_block" combine_pack_patterns="true">
          ...
          <mux name="a_in" input="ff_a[17:0].Q mult_block.a" output="mult.a" bus="true">
            <pack_pattern name="mult_a_reg" in_port="ff_a[17:0].Q" out_port="mult.a"/>
          </mux>
          <mux name="b_in" input="ff_b[17:0].Q mult_block.b" output="mult.b" bus="true">
            <pack_pattern name="mult_b_reg" in_port="ff_b[17:0].Q" out_port="mult.b"/>
          </mux>
          ...
        </pb_type>

    Here VPR adds the pack pattern ``mult_a_reg+mult_b_reg``, which contains the multiplier and the registers of both ports.
    VPR tries it first because it contains more primitives than either original pattern.
    The original patterns remain available for netlists with only one registered input port.

    Two pack patterns of the block are combined when all of the following hold:

    * Neither of them is a carry chain (see *Special Case* above).
    * They contain at least one common primitive.
    * They do not share a pin on a primitive or an intermediate ``<pb_type>``.
      Patterns that share a pin reuse a connection or compete for the same input or wire, so VPR does not combine them.
    * They do not require different modes of the same physical block instance.

    Generated patterns can be combined again.
    For example, three patterns ``A``, ``B`` and ``C`` that share a primitive and satisfy these rules produce ``A+B``, ``A+C``, ``B+C`` and ``A+B+C``.
    Each generated name joins the original pattern names with ``+``.
    VPR uses the set of pins to identify duplicates, so it does not add the same combination twice or duplicate an existing pattern.
    A generated name must not conflict with another pattern name; VPR reports an architecture error if it does.
    VPR reports the number of combined pack patterns in its log (``Combined pack patterns: <N>``).

    .. note::

        All primitives and connections of a combined pattern must match the netlist before it forms a molecule, just as for other non-chain patterns.
        Each combination therefore needs its own pattern to cover netlists with different registered ports.
        If all combinations of ``N`` patterns are valid and none already exist, VPR adds ``2^N - N - 1`` patterns.
        Generating and matching these patterns increases run time and memory use.

    .. note::

        VPR builds one pattern per name, using the first matching instance in the architecture.
        The combination checks use the primitives from that instance.
        Reuse a name only for the same structure wherever it appears.
        If several block types use those names, enable the attribute on each type so they all receive the generated annotations.
        If a block type has only some of the patterns, list the block type with the complete set first in the architecture file, or give the smaller block's patterns different names.

    .. warning::

        Every atom in a combined molecule must fit in one logic block with all of its routing and control requirements satisfied.
        For example, the architecture may give two register banks a shared clock, enable or reset pin, while the netlist drives the banks with different control signals.
        A combined molecule containing those banks cannot fit, and packing stops with ``Can not find any logic block that can implement molecule``.
        Enable this attribute only when the combined netlist connections are enough to guarantee that the parts can share a block.

    **Example:**

    Consider a classic basic logic element (BLE) that consists of a LUT with an optionally registered flip-flop.
    If a LUT is followed by a flip-flop in the netlist, the architect would want the flip-flop to be packed with the LUT in the same BLE in VPR.
    To give VPR a hint that these blocks should be connected together, the architect would label the interconnect connecting the LUT and flip-flop pair as a pack_pattern:

    .. code-block:: xml

        <pack_pattern name="ble" in_port="lut.out" out_port="ff.D"/>

    .. figure:: pack_pattern_example.*

        Pack Pattern Example.

.. _arch_classes:

Classes
~~~~~~~
Using these structures, we believe that one can describe any digital complex logic block.
However, we believe that certain kinds of logic structures are common enough in FPGAs that special shortcuts should be available to make their specification easier.
These logic structures are: flip-flops, LUTs, and memories.
These structures are described using a ``class=string`` attribute in the ``<pb_type>`` primitive.
The classes we offer are:

.. arch:tag:: class="lut"

    Describes a K-input lookup table.

    The unique characteristic of a lookup table is that all inputs to the lookup table are logically equivalent.
    When this class is used, the input port must have a ``port_class="lut_in"`` attribute and the output port must have a ``port_class="lut_out"`` attribute.

.. arch:tag:: class="flipflop"

    Describes a flipflop.

    Input port must have a ``port_class="D"`` attribute added.
    Output port must have a ``port_class="Q"`` attribute added.
    Clock port must have a ``port_class="clock"`` attribute added.

.. arch:tag:: class="memory"

    Describes a memory.

    Memories are unique in that a single memory physical primitive can hold multiple, smaller, logical memories as long as:

    #. The address, clock, and control inputs are identical and
    #. There exists sufficient physical data pins to satisfy the netlist memories when the different netlist memories are merged together into one physical memory.

    Different types of memories require different attributes.

    **Single Port Memories Require:**

    * An input port with ``port_class="address"`` attribute
    * An input port with ``port_class="data_in"`` attribute
    * An input port with ``port_class="write_en"`` attribute
    * An input port with ``port_class="read_en"`` attribute (optional)
    * An output port with ``port_class="data_out"`` attribute
    * A clock port with ``port_class="clock"`` attribute


    **Dual Port Memories Require:**

    * An input port with ``port_class="address1"`` attribute
    * An input port with ``port_class="data_in1"`` attribute
    * An input port with ``port_class="write_en1"`` attribute
    * An input port with ``port_class="read_en1"`` attribute (optional)
    * An input port with ``port_class="address2"`` attribute
    * An input port with ``port_class="data_in2"`` attribute
    * An input port with ``port_class="write_en2"`` attribute
    * An input port with ``port_class="read_en2"`` attribute (optional)
    * An output port with ``port_class="data_out1"`` attribute
    * An output port with ``port_class="data_out2"`` attribute
    * A clock port with ``port_class="clock"`` attribute

    .. note::
        Memory port class values support an optional numeric suffix to identify the port's index (e.g. ``address``, ``address1``, ``address2``).
        The un-suffixed form (e.g. ``address``) is equivalent to index 1 (i.e. ``address1``).
        This generalizes to N-port memories: use ``addressN``, ``data_inN``, ``write_enN``, ``read_enN``, and ``data_outN`` for each port index N ≥ 1.


Timing
~~~~~~

.. seealso:: For examples of primitive timing modeling specifications see the :ref:`arch_model_timing_tutorial`

Timing is specified through tags contained with in ``pb_type``, ``complete``, ``direct``, or ``mux`` tags as follows:

.. arch:tag:: <delay_constant max="float" min="float" in_port="string" out_port="string"/>

    :opt_param max: The maximum delay value.
    :opt_param min: The minimum delay value.
    :req_param in_port: The input port name.
    :req_param out_port: The output port name.

    Specifies a maximum and/or minimum delay from in_port to out_port.

    * If ``in_port`` and ``out_port`` are non-sequential (i.e. combinational), specifies the combinational path delay between them.
    * If ``in_port`` and ``out_port`` are sequential (i.e. have ``T_setup`` and/or ``T_clock_to_Q`` tags), specifies the combinational delay between the primitive's input and/or output registers.

    .. note:: At least one of the ``max`` or ``min`` attributes must be specified

    .. note:: If only one of ``max`` or ``min`` are specified the unspecified value is implicitly set to the same value

.. arch:tag:: <delay_matrix type="{max | min}" in_port="string" out_port="string"> matrix </delay>

    :req_param type: Specifies the delay type.
    :req_param in_port: The input port name.
    :req_param out_port: The output port name.
    :req_param matrix: The delay matrix.

    Describe a timing matrix for all edges going from ``in_port`` to ``out_port``.
    Number of rows of matrix should equal the number of inputs, number of columns should equal the number of outputs.

    * If ``in_port`` and ``out_port`` are non-sequential (i.e. combinational), specifies the combinational path delay between them.
    * If ``in_port`` and ``out_port`` are sequential (i.e. have ``T_setup`` and/or ``T_clock_to_Q`` tags), specifies the combinational delay between the primitive's input and/or output registers.

    **Example:**
    The following defines a delay matrix for a 4-bit input port ``in``, and 3-bit output port ``out``:

    .. code-block:: xml

        <delay_matrix type="max" in_port="in" out_port="out">
            1.2e-10 1.4e-10 3.2e-10
            4.6e-10 1.9e-10 2.2e-10
            4.5e-10 6.7e-10 3.5e-10
            7.1e-10 2.9e-10 8.7e-10
        </delay_matrix>

    .. note:: To specify both ``max`` and ``min`` delays two ``<delay_matrix>`` should be used.

.. arch:tag:: <T_setup value="float" port="string" clock="string"/>

    :req_param value: The setup time value.
    :req_param port: The port name the setup constraint applies to.
    :req_param clock: The port name of the clock the setup constraint is specified relative to.

    Specifies a port's setup constraint.

    * If ``port`` is an input, specifies the external setup time of the primitive's input register (i.e. for paths terminating at the input register).
    * If ``port`` is an output, specifies the internal setup time of the primitive's output register (i.e. for paths terminating at the output register) .

    .. note:: Applies only to primitive ``<pb_type>`` tags

.. arch:tag:: <T_hold value="float" port="string" clock="string"/>

    :req_param value: The hold time value.
    :req_param port: The port name the setup constraint applies to.
    :req_param clock: The port name of the clock the setup constraint is specified relative to.

    Specifies a port's hold constraint.

    * If ``port`` is an input, specifies the external hold time of the primitive's input register (i.e. for paths terminating at the input register).
    * If ``port`` is an output, specifies the internal hold time of the primitive's output register (i.e. for paths terminating at the output register) .

    .. note:: Applies only to primitive ``<pb_type>`` tags

.. arch:tag:: <T_clock_to_Q max="float" min="float" port="string" clock="string"/>

    :opt_param max: The maximum clock-to-Q delay value.
    :opt_param min: The minimum clock-to-Q delay value.
    :req_param port: The port name the delay value applies to.
    :req_param clock: The port name of the clock the clock-to-Q delay is specified relative to.

    Specifies a port's clock-to-Q delay.

    * If ``port`` is an input, specifies the internal clock-to-Q delay of the primitive's input register (i.e. for paths starting at the input register).
    * If ``port`` is an output, specifies the external clock-to-Q delay of the primitive's output register (i.e. for paths starting at the output register) .

    .. note:: At least one of the ``max`` or ``min`` attributes must be specified

    .. note:: If only one of ``max`` or ``min`` are specified the unspecified value is implicitly set to the same value

    .. note:: Applies only to primitive ``<pb_type>`` tags


Modeling Sequential Primitive Internal Timing Paths
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
.. seealso:: For examples of primitive timing modeling specifications see the :ref:`arch_model_timing_tutorial`

By default, if only ``<T_setup>`` and ``<T_clock_to_Q>`` are specified on a primitive ``pb_type`` no internal timing paths are modeled.
However, such paths can be modeled by using ``<delay_constant>`` and/or ``<delay_matrix>`` can be used in conjunction with ``<T_setup>`` and ``<T_clock_to_Q>``.
This is useful for modeling the speed-limiting path of an FPGA hard block like a RAM or DSP.

As an example, consider a sequential black-box primitive named ``seq_foo`` which has an input port ``in``, output port ``out``, and clock ``clk``:

.. code-block:: xml

    <pb_type name="seq_foo" blif_model=".subckt seq_foo" num_pb="1">
        <input name="in" num_pins="4"/>
        <output name="out" num_pins="1"/>
        <clock name="clk" num_pins="1"/>

        <!-- external -->
        <T_setup value="80e-12" port="seq_foo.in" clock="clk"/>
        <T_clock_to_Q max="20e-12" port="seq_foo.out" clock="clk"/>

        <!-- internal -->
        <T_clock_to_Q max="10e-12" port="seq_foo.in" clock="clk"/>
        <delay_constant max="0.9e-9" in_port="seq_foo.in" out_port="seq_foo.out"/>
        <T_setup value="90e-12" port="seq_foo.out" clock="clk"/>
    </pb_type>

To model an internal critical path delay, we specify the internal clock-to-Q delay of the input register (10ps), the internal combinational delay (0.9ns) and the output register's setup time (90ps). The sum of these delays corresponds to a 1ns critical path delay.

.. note:: Primitive timing paths with only one stage of registers can be modeled by specifying ``<T_setup>`` and ``<T_clock_to_Q>`` on only one of the ports.

Power
~~~~~

.. seealso:: :ref:`power_estimation`, for the complete list of options, their descriptions, and required sub-fields.

.. arch:tag:: <power method="string">contents</power>

    :opt_param method:

        Indicates the method of power estimation used for the given pb_type.

        Must be one of:

            * ``specify-size``
            * ``auto-size``
            * ``pin-toggle``
            * ``C-internal``
            * ``absolute``
            * ``ignore``
            * ``sum-of-children``

        **Default:** ``auto-size``.

        .. seealso:: :ref:`Power Architecture Modelling <power_arch_modeling>` for a detailed description of the various power estimation methods.

    The ``contents`` of the tag can consist of the following tags:

      * ``<dynamic_power>``
      * ``<static_power>``
      * ``<pin>``


.. arch:tag:: <dynamic_power power_per_instance="float" C_internal="float"/>

    :opt_param power_per_instance: Absolute power in Watts.
    :opt_param C_internal: Block capacitance in Farads.

.. arch:tag:: <static_power power_per_instance="float"/>

    :opt_param power_per_instance: Absolute power in Watts.

.. arch:tag:: <port name="string" energy_per_toggle="float" scaled_by_static_prob="string" scaled_by_static_prob_n="string"/>

    :req_param name: Name of the port.
    :req_param energy_per_toggle: Energy consumed by a toggle on the port specified in ``name``.
    :opt_param scaled_by_static_prob: Port name by which to scale ``energy_per_toggle`` based on its logic high probability.
    :opt_param scaled_by_static_prob_n: Port name by which to scale ``energy_per_toggle`` based on its logic low probability.

NoC Description
---------------

The ``<noc>`` tag is an optional tag and its contents allows designers to describe a NoC on an FPGA device.
The ``<noc>`` tag is the top level tag for the NoC description and its attributes define the overall properties
of the NoC; refer below for its contents.

.. arch:tag:: <noc link_bandwidth="float" link_latency="float" router_latency="float" noc_router_tile_name="string">

    :req_param link_bandwidth:
        Specifies the maximum bandwidth in bits-per-second (bps) that a link in the NoC can support

    :req_param link_latency:
        Specifies the delay in seconds seen by a flit as it travels from one physical NoC router to another using a NoC link.

    :req_param router_latency:
        Specifies the un-loaded delays in seconds as it travels through a physical router.
    
    :req_param noc_router_tile_name:
        Specifies a string which represents the name used to identify a NoC router tile (physical hard block) in the 
        corresponding FPGA architecture. This information is needed to create a model of the NoC.

The ``<noc>`` tag contains either a ``<topology>`` tag or a ``<mesh>`` tag (but not both) which describes the topology of the NoC.

NoC topology
~~~~~~~~~~~~

The ``<topology>`` tag can be used to specify an arbitrary topology by enumerating each router and its connections.
The ``<topology>`` tag consists of multiple ``<router>`` tags.

Below is an example of how the ``<topology>`` tag is used.

.. code-block:: xml

    <topology>
        <!--A number of <router> tags go here-->
    </topology>

The ``<router>`` tag and its contents are described below.

.. arch:tag:: <router id="int" positionx="float" positiony="float" connections="int int int int ...">

    This tag represents a single physical NoC router on the FPGA device and specifies how it is connected within the NoC.

    :req_param  id:
        Specifies a user identification (ID) number which is associate to the physical
        router that this tag is identifying. This ID is used to report errors and
        warnings to the user.

    :req_param positionx:
        Specifies the horizontal position of the physical router block that this
        tag is identifying. This position does not have to be exact, it can
        be an approximate value.

    :req_param positiony:
        Specifies the vertical position of the physical router block that this
        tag is identifying. This position does not have to be exact, it can
        be an approximate value.

    :req_param connections:
        Specifies a list of numbers separated by spaces which are the user IDs supplied to other
        ``<router>`` tags. This describes how the current physical Noc router
        that this tag is identifying is connected to the other physical NoC routers on the device.

    Below is an example of the ``<router>`` tag which identifies a physical router located near (0,0) with ID 0. This router
    is also connected to two other routers identified by IDs 1 and 2.

    .. code-block:: xml

        <router id="0" positionx="0" positiony="0" connections="1 2"/>

NoC mesh topology
~~~~~~~~~~~~~~~~~

As an alternative to the ``<topology>`` tag, the ``<mesh>`` tag can be used to automatically generate a
uniform 2D mesh NoC topology. The mesh consists of ``size`` x ``size`` routers per layer, evenly distributed
within the specified rectangular region of the device. Routers are connected to their immediate neighbours
(left, right, above, below, and vertically adjacent layers where applicable).
Router IDs are assigned starting from 0 at the bottom-left corner of the first layer and increasing
in row-major order across layers.

.. arch:tag:: <mesh startx="float" endx="float" starty="float" endy="float" startlayer="int" endlayer="int" size="int">

    :req_param startx:
        Specifies the horizontal position of the left edge of the rectangular region in which the
        mesh of NoC routers is placed.

    :req_param endx:
        Specifies the horizontal position of the right edge of the rectangular region in which the
        mesh of NoC routers is placed.

    :req_param starty:
        Specifies the vertical position of the bottom edge of the rectangular region in which the
        mesh of NoC routers is placed.

    :req_param endy:
        Specifies the vertical position of the top edge of the rectangular region in which the
        mesh of NoC routers is placed.

    :opt_param startlayer:
        Specifies the index of the first device layer on which NoC routers are placed.
        Defaults to ``0`` if not provided.

    :opt_param endlayer:
        Specifies the index of the last device layer on which NoC routers are placed.
        Defaults to ``0`` if not provided.
        Must be greater than or equal to ``startlayer``.

    :req_param size:
        Specifies the number of routers along each dimension of the mesh grid.
        A value of ``N`` produces an ``N`` x ``N`` grid of routers per layer,
        for a total of ``N * N * (endlayer - startlayer + 1)`` routers.
        Must be greater than ``1``.

    The first and last router in each row or column are positioned on the boundary of the
    specified region. The remaining routers are evenly spaced within the region.

    Below is an example of the ``<mesh>`` tag which creates a 3x3 mesh of NoC routers
    spanning the device region from (0,0) to (10,10) on a single layer.

    .. code-block:: xml

        <mesh startx="0" endx="10" starty="0" endy="10" size="3"/>

NoC Description Example
~~~~~~~~~~~~~~~~~~~~~~~

Below is an example which describes a NoC architecture which has 4 physical routers that are connected to each other to form a
2x2 mesh topology using the ``<topology>`` tag.

.. code-block:: xml

    <!-- Description of a 2x2 mesh NoC-->
    <noc link_bandwidth="1.2e9" router_latency="1e-9" link_latency="1e-9" noc_router_tile_name="noc_router_adapter">
        <topology>
                <router id="0" positionx="0" positiony="0" connections="1 2"/>
                <router id="1" positionx="5" positiony="0" connections="0 3"/>
                <router id="2" positionx="0" positiony="5" connections="0 3"/>
                <router id="3" positionx="5" positiony="5" connections="1 2"/>
        </topology>
    </noc>

The same 2x2 topology can be described more concisely using the ``<mesh>`` tag.

.. code-block:: xml

    <!-- Description of a 2x2 mesh NoC using the <mesh> tag -->
    <noc link_bandwidth="1.2e9" router_latency="1e-9" link_latency="1e-9" noc_router_tile_name="noc_router_adapter">
        <mesh startx="0" endx="5" starty="0" endy="5" size="2"/>
    </noc>

.. _wire_segments_format:

Wire Segments
-------------

The content within the ``<segmentlist>`` tag consists of a group of ``<segment>`` tags.
The ``<segment>`` tag and its contents are described below.

.. arch:tag:: <segment axis="{x|y|z}" name="unique_name" length="int" type="{bidir|unidir}" res_type="{GCLK|GENERAL}" freq="float" Rmetal="float" Cmetal="float">content</segment>


    :opt_param axis:
        Specifies if the given segment applies to x, y, or z channels only. If this tag is not given, it is assumed that the given segment
        description applies to both x-directed and y-directed channels (and not to z-directed channels).

        .. note:: It is required that both x and y segment axis details are given or that at least one segment within ``segmentlist`` 
            is specified without the ``axis`` tag (i.e. at least one segment applies to both x-directed and y-directed 
            channels). For 3-d architectures, it is required that at least one wire segment with `axis="z"` is defined.

    :req_param name:
        A unique alphanumeric name to identify this segment type.

    :req_param length:
        Either the number of logic blocks spanned by each segment, or the keyword ``longline``.
        Longline means segments of this type span the entire FPGA array.

        .. note:: ``longline`` is only supported for ``bidir`` routing

    :opt_param res_type:
        Specifies whether the segment belongs to the general or a clock routing network. If this tag is not specified, the resource type for
        the segment is considered to be GENERAL (i.e. regular routing).
  
    :req_param freq:
        The supply of routing tracks composed of this type of segment.
        VPR automatically determines the percentage of tracks for each segment type by taking the frequency for the type specified and dividing with the sum of all frequencies.
        It is recommended that the sum of all segment frequencies be in the range 1 to 100.

    :req_param Rmetal:
        Resistance per unit length (in terms of logic blocks) of this wiring track, in Ohms.
        For example, a segment of length 5 with Rmetal = 10 Ohms / logic block would have an end-to-end resistance of 50 Ohms.

    :req_param Cmetal:
        Capacitance per unit length (in terms of logic blocks) of this wiring track, in Farads.
        For example, a segment of length 5 with Cmetal = 2e-14 F / logic block would have a total metal capacitance of 10e-13F.

    :req_param type:
        This is either unidirectional or bidirectional and indicates whether a segment has multiple drive points (bidirectional), or a single driver at one end of the wire segment (unidirectional).
        All segments must have the same type (i.e., directionality) value.
        See :cite:`lemieux_directional_and_singale_driver_wires` for a description of unidirectional single-driver wire segments.

    :req_param content:
        The switch names and the depopulation pattern as described below.

.. _fig_sb_pattern:

.. figure:: sb_pattern.*

    Switch block and connection block pattern example with four tracks per channel

.. arch:tag:: <sb type="pattern">int list</sb>

    This tag describes the switch block depopulation (as illustrated in :numref:`fig_sb_pattern`) for this particular wire segment.
    For example, the first length 6 wire in the figure below has an sb pattern of ``1 0 1 0 1 0 1``.
    The second wire has a pattern of ``0 1 0 1 0 1 0``.
    A ``1`` indicates the existence of a switch block and a ``0`` indicates that there is no switch box at that point.
    Note that there are 7 entries in the integer list for a length 6 wire.
    For a length L wire there must be L+1 entries separated by spaces.

    .. note:: Can not be specified for ``longline`` segments (which assume full switch block population)

    .. note:: This tag may be omitted for segments with ``freq="0"`` (i.e. segments that contribute no tracks to the channel).

.. arch:tag:: <cb type="pattern">int list</cb>

    This tag describes the connection block depopulation (as illustrated by the circles in :numref:`fig_sb_pattern`) for this particular wire segment.
    For example, the first length 6 wire in the figure below has an sb pattern of ``1 1 1 1 1 1``.
    The third wire has a pattern of ``1 0 0 1 1 0``.
    A ``1`` indicates the existence of a connection block and a ``0`` indicates that there is no connection box at that point.
    Note that there are 6 entries in the integer list for a length 6 wire.
    For a length L wire there must be L entries separated by spaces.

    .. note:: Can not be specified for ``longline`` segments (which assume full connection block population)

    .. note:: This tag may be omitted for segments with ``freq="0"`` (i.e. segments that contribute no tracks to the channel).

.. arch:tag:: <mux name="string"/>

    :req_param name: Name of the mux switch type used to drive this type of segment by default, from both block outputs and other wires. This information is used during rr-graph construction, and a custom switch block can override this switch type for specific connections if desired.
                     The switch type specified with the <mux> tag will be used for both the incrementing and decrementing wires within this segment. 
                     If more control is needed, the mux_inc and mux_dec tags can be used to assign different muxes to drive incremental and decremental wires within the segment.

    .. note:: This tag is only supported for unidirectional routing.

    Tag must be included and ``name`` must be the same as the name you give in ``<switch type="mux" name="...``

.. arch:tag:: <mux_inc name="string"/>

    :req_param name: 
        Name of the mux switch type used to drive the incremental wires in this segment from both block outputs and other wires.
        Incremental wires are tracks within this segment that are heading in the "right" direction on the x-axis and the "top" direction on the y-axis.
        This information is used during rr-graph construction, and a custom switch block can override this switch type for specific connections if desired.

    .. note:: This tag is only supported for unidirectional routing.

.. arch:tag:: <mux_dec name="string">
    
    :req_param name: 
        Name of the mux switch type used to drive the decremental wires in this segment from both block outputs and other wires.
        Incremental wires are tracks within this segment that are heading in the "left" direction on the x-axis and the "bottom" direction on the y-axis.
        This information is used during rr-graph construction, and a custom switch block can override this switch type for specific connections if desired.

    .. note:: This tag is only supported for unidirectional routing.

    .. note:: For unidirectional segments, either <mux> tag or both <mux_inc> and <mux_dec> should be defined in the architecture file. If only the <mux> tag is defined, we assume that the same mux drives both incremental and decremental wires within this segment.     

.. arch:tag:: <mux_inter_die name="string"/>

    :req_param name: Name of the mux switch type used to drive this segment type when the driver (block outputs and other wires) is located on a different die than the segment. This information is utilized during rr-graph construction.

    Tag must be included and ``name`` must be the same as the name you give in ``<switch type="mux" name="...``


.. arch:tag:: <wire_switch name="string"/>

    :req_param name: Name of the switch type used by other wires to drive this type of segment by default. This information is used during rr-graph construction, and a custom switch block can override this switch type for specific connections if desired.

    Tag must be included and the name must be the same as the name you give in ``<switch type="tristate|pass_gate" name="...`` for the switch which represents the wire switch in your architecture.

    .. note:: This tag is only supported for bidirectional routing.

.. arch:tag:: <opin_switch name="string"/>

    :req_param name: Name of the switch type used by block pins to drive this type of segment.

    Tag must be included and ``name`` must be the same as the name you give in ``<switch type="tristate|pass_gate" name="...`` for the switch which represents the output pin switch in your architecture.

    .. note:: This tag is only supported for bidirectional routing.

.. _clock_architecture:

Clocks
------

There are two options for describing clocks.
One method allows you to specify clocking purely for power estimation, see :ref:`clock_power_format`.
The other method allows you to specify a clock architecture that is used as part of the routing resources, see :ref:`clock_architecture_format`.
Both methods should not be used in tandem.

.. _clock_power_format:

Specifying Clocking Purely for Power Estimation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The clocking configuration is specified with ``<clock>`` tags within the ``<clocks>`` section.

.. note:: Currently the information in the ``<clocks>`` section is only used for power estimation.

.. seealso:: :ref:`power_estimation` for more details.

.. arch:tag:: <clock C_wire="float" C_wire_per_m="float" buffer_size={"float"|"auto"}/>

    :opt_param C_wire: The absolute capacitance, in Farads, of the wire between each clock buffer.
    :opt_param C_wire_per_m: The wire capacitance, in Farads per Meter.
    :opt_param buffer_size: The size of each clock buffer.

.. _clock_architecture_format:

Specifying a Clock Architecture
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The element ``<clocknetworks>`` contains three sub-elements that collectively describe the clock architecture: the wiring parameters ``<metal_layers>``, the clock distribution ``<clock_network>``, and the clock connectivity ``<clock_routing>``.

    .. note:: The clock network architecture defined in this structure is assigned the fixed default name ``"clock_network"``. When the user wants to specify a net to be routed through the defined clock architecture using a :ref:`global routing constraints file <global_routing_constraints>`, the network name attribute in the constraint tag must be set to ``"clock_network"``.

.. _clock_arch_example:

Clock Architecture Example
^^^^^^^^^^^^^^^^^^^^^^^^^^

The following example shows how a rib-spine (row/column) style clock architecture can be defined.

.. code-block:: xml

    <clocknetworks>
        <metal_layers>
            <metal_layer name="global_spine" Rmetal="50.42" Cmetal="20.7e-15"/>
            <metal_layer name="global_rib" Rmetal="50.42" Cmetal="20.7e-15"/>
        </metal_layers>

        <!-- Full Device: Center Spine -->
        <clock_network  name="spine1" num_inst="2">
            <spine metal_layer="global_spine" x="W/2" starty="0" endy="H">
                <switch_point type="drive" name="drive_point" yoffset="H/2" buffer="drive_buff"/>
                <switch_point type="tap" name="taps" yoffset="0" yincr="1"/>
            </spine>
        </clock_network>

        <!-- Full Device: Each Grid Row -->
        <clock_network  name="rib1" num_inst="2">
            <rib metal_layer="global_rib" y="0" startx="0" endx="W" repeatx="W" repeaty="1">
                <switch_point type="drive" name="drive_point" xoffset="W/2" buffer="drive_buff"/>
                <switch_point type="tap" name="taps" xoffset="0" xincr="1"/>
            </rib>
        </clock_network>

        <clock_routing>
            <!-- connections from inter-block routing to central spine -->
            <tap from="ROUTING" to="spine1.drive_point" locationx="W/2" locationy="H/2" switch="general_routing_switch" fc_val="1.0"/>

            <!-- connections from spine to rib -->
            <tap from="spine1.taps" to="rib1.drive_point" switch="general_routing_switch" fc_val="0.5"/>

            <!-- connections from rib to clock pins -->
            <tap from="rib1.taps" to="CLOCK" switch="ipin_cblock" fc_val="1.0"/>
        </clock_routing >
    </clocknetworks >

.. _spine_visual:

.. figure:: vertical_distribution.*

    ``<spine>`` "spine1" vertical clock wire example.
    The two spines (``num_inst="2"``) are located horizontally at ``W/2`` (in the middle of the device), and spans the entire height of the device (0..H).
    The drive points are located at ``H/2``, with tap points located at unit increments along their length.
    Buffers of  ``drive_buff`` type (would be defined in ``<switches>``) are used to drive the two halves of the spines.

.. _rib_visual:

.. figure:: horizontal_distribution.*

    ``<rib>`` "rib1" horizontal clock wire example.
    Each rib spans the full width of the device (0..W), with the drive points located at the mid-point (``W/2``), and tap points in unit increments along each rib.
    There are two ribs at each vertical location (``num_inst="2"``), and pairs of ribs are stamped out at each row of the device (``repeaty="1"``).

.. _clock_architecture_tags:

Clock Architecture Tags
^^^^^^^^^^^^^^^^^^^^^^^

The ``<metal_layers>`` element describes the per unit length electrical parameters, resistance (``Rmetal``) and capacitance (``Cmetel``), used to implement the clock distribution wires.
Wires are modeled solely based on ``Rmetal`` and ``Cmetal`` parameters which are derived from the physical implementation of the metal layer width and spacing.
There can be one or more wiring implementation options (metal layer, width and spacing) that are used by the later clock network specification and each is described in a separate ``<metal_layer>`` sub-element.
The syntax of the wiring electrical information is:

.. arch:tag:: <metal_layer name="string" Rmetal="float" Cmetal="float"/>

    :req_param name: A unique string for reference.
    :req_param Rmetal: The resistance in Ohms of the wire per unit block in the FPGA architecture; a unit block usually corresponds to a logic cluster.
    :req_param Cmetal: The capacitance in Farads of the wire per unit block.

The ``<clock_network>`` element contains sub-elements that describe the clock distribution wires for the clock architecture.
There could be more than one ``<clock_network>`` element to describe separate types of distribution wires.
The high-level start tag for a clock network is as follows:

.. arch:tag:: <clock_network name="string" num_inst="integer">

    :req_param name: A unique string for reference.
    :req_param num_inst: which describes the number of parallel instances of the clock distribution types described in the ``<clock_network>`` sub-elements.

    .. note::
        Many parameters used in the following clock architecture tags take an espression (``expr``) as an argument similar to :ref:`grid_expressions`.
        However, only a subset of special variables are supported: ``W`` (device width) and ``H`` (device height).

    The supported clock distribution types are ``<spine>``, ``<rib>``, and ``<clock_switch_grid>``.
    *Spines* are used to describe vertical clock distribution wires.
    *Ribs* are used to describe a horizontal clock distribution wire.
    A *clock switch grid* (:ref:`clock_switch_grid_format`) describes a grid of clock switch boxes, rather than a single wire.
    See :ref:`clock_arch_example` and accompanying figures :numref:`spine_visual` and :numref:`rib_visual` for example use of ``<spine>`` and ``<rib>`` parameters.

    .. arch:tag:: <spine metal_layer="string" x="expr" starty="expr" endy="expr" repeatx="expr" repeaty="expr" endx="expr"/>

        :req_param metal_layer: A referenced metal layer that sets the unit resistance and capacitance of the distribution wire over the length of the wire.
        :req_param starty:
            The start y grid location, of the wire which runs parallel to the y-axis from starty and ends at endy, inclusive.
            Value can be relative to the device size.
        :req_param endy: The end of y grid location of the wire. Value can be relative to the device size.
        :req_param x: The location of the spine with respect to the x-axis. Value can be relative to the device size.
        :opt_param repeatx: The horizontal repeat factor of the spine along the device. Value can be relative to the device size. **Default:** ``W`` (device width, i.e. the spine is not repeated).
        :opt_param repeaty: The vertical repeat factor of the spine along the device. Value can be relative to the device size. **Default:** ``H`` (device height).
        :opt_param endx:
            Upper bound, in the spine's own repeat (``repeatx``) direction, on how far the spine is stamped out across the device.
            Lets a spine repeat within only part of the device (e.g. one clock quadrant) instead of always spanning the full device width.
            Value can be relative to the device size.
            **Default:** ``W`` (i.e. repeat all the way to the device edge).

    The provided example clock network (:ref:`clock_arch_example`) defines two spines, and neither repeats as each spans the entire height of the device and is locally at the horizontal midpoint of the device.

    .. arch:tag:: <rib metal_layer="string" y="expr" startx="expr" endx="expr" repeatx="expr" repeaty="expr" endy="expr"/>

        :req_param metal_layer: A referenced metal layer that sets the unit resistance and capacitance of the distribution wire over the length of the wire.
        :req_param startx:
            The start x grid location, of the wire which runs parallel to the x-axis from startx and ends at endx, inclusive.
            Value can be relative to the device size.
        :req_param endx: The end of x grid location of the wire. Value can be relative to the device size.
        :req_param y: The location of the rib with respect to the y-axis. Value can be relative to the device size.
        :opt_param repeatx: The horizontal repeat factor of the rib along the device. Value can be relative to the device size. **Default:** ``W`` (device width).
        :opt_param repeaty: The vertical repeat factor of the rib along the device. Value can be relative to the device size. **Default:** ``H`` (device height, i.e. the rib is not repeated).
        :opt_param endy:
            Upper bound, in the rib's own repeat (``repeaty``) direction, on how far the rib is stamped out across the device.
            Lets a rib repeat within only part of the device (e.g. one clock quadrant) instead of always spanning the full device height.
            Value can be relative to the device size.
            **Default:** ``H`` (i.e. repeat all the way to the device edge).

    Along each spine and rib is a group of switch points.
    Switch points are used to describe drive or tap locations along the clock distribution wire, and are enclosed in the relevant ``<rib>`` or ``<spine>`` tags:

    .. arch:tag:: <switch_point type="{drive | tap}" name="string" yoffset="expr" xoffset="expr" xincr="expr" yincr="expr" switch_name="string">

        :req_param type:
            * ``drive`` -- Drive points are where the clock distribution wire can be driven by a routing switch or buffer.
            * ``tap`` --  Tap points are where it can drive a routing switch or buffer to send a signal to a different ``clock_network`` or logicblock.
        :opt_param xoffset: (Only for ``rib`` network) Offset from the ``startx`` of a rib network.
        :opt_param yoffset: (Only for ``spine`` network) Offset from the ``starty`` of a spine network.
        :opt_param xincr: (Only for rib ``tap`` points) Repeats this tap point every ``xincr`` grid columns along the rib, instead of at just one location. **Default:** ``0`` (no repeat, i.e. a single tap).
        :opt_param yincr: (Only for spine ``tap`` points) Repeats this tap point every ``yincr`` grid rows along the spine, instead of at just one location. **Default:** ``0`` (no repeat, i.e. a single tap).
        :req_param switch_name:
            (Required only for ``drive`` points) A reference to a pre-defined routing switch; specified by ``<switch>`` tag, see Section :ref:`arch_switches`.
            This switch will be used at the drive point.
            The clock architecture generator uses two of these buffers to drive the two portions of this ``clock_network`` wire when it is split at the drive point, see Figures :numref:`rib_visual` and :numref:`spine_visual`.

        .. note::

            A single ``<switch_point>`` specification may define a *set* of tap points (``type="tap"``, with either ``xincr`` or ``yincr``), or a single drive point (``type="drive"``)

    .. _clock_switch_grid_format:

    A ``<clock_switch_grid>`` describes a dedicated grid of clock switch boxes, stamped out every ``repeatx``/``repeaty`` grid locations.
    Unlike ``<spine>``/``<rib>``, it is not a single wire: every switch box connects to its neighboring switch boxes' wires according to a configurable switch-block pattern, and drive/tap points (its own nested ``<switch_point>`` tag, distinct from the rib/spine ``<switch_point>`` above) are placed at specific ``(x, y)`` switch box locations rather than at an offset along a wire.

    .. note::

        A ``<clock_switch_grid>`` does not use the general routing fabric's ``<segmentlist>`` (:ref:`wire_segments_format`) at all: there is no explicit per-wire ``<segment>`` entry, and consequently no ``length``, ``freq``, ``Rmetal``/``Cmetal``, or ``<sb>``/``<cb>`` depopulation pattern to set for it.
        Instead, each wire's span between switch boxes is implied by this tag's own ``repeatx``/``repeaty`` (the switch-box spacing, in grid tiles) and ``length`` (in switch-box *hops*, not tiles): a wire spans ``length`` * ``repeatx`` tiles horizontally, or ``length`` * ``repeaty`` tiles vertically.
        A wire is fully populated along its span (unlike general routing, there is no partial ``<sb>``/``<cb>`` pattern), but wire-to-wire turns are only available at a wire's own endpoints, not at every switch box it merely passes through; see ``length`` below.
        Likewise, wire resistance/capacitance come from the referenced ``metal_layer`` (scaled by the wire's tile span) rather than a per-segment ``Rmetal``/``Cmetal``.

    The following example instantiates a single (``num_inst="1"``) clock switch grid named ``global_clk_switch_network``:

    .. code-block:: xml

        <clock_network name="global_clk_switch_network" num_inst="1">
          <clock_switch_grid metal_layer="global_clk_switch_network" startx="0" starty="0" repeatx="1" repeaty="1" chan_w="4" switch_name="drive_buff" directionality="bidir">
            <switch_point type="drive" name="drive" xoffset="0" yoffset="H/2" switch_name="drive_buff"/>
            <switch_point type="tap" name="tap" xoffset="0" yoffset="0" xincr="1" yincr="1"/>
          </clock_switch_grid>
        </clock_network>

    ``startx="0" starty="0"`` anchors the grid at the bottom-left of the device, and ``repeatx="1" repeaty="1"`` places a switch box at *every* grid tile, each with ``chan_w="4"`` tracks on its inter-switch-box wires.
    Since neither ``switch_block_type`` nor ``length`` is given, every switch box uses the default ``full`` pattern (every incident wire connects to every other incident wire) and every wire spans exactly one switch-box pitch (one tile, since ``repeatx``/``repeaty`` are ``1``).
    The single ``drive`` switch point sits at grid column ``0`` (``xoffset="0"``, relative to ``startx``), row ``H/2`` (the vertical middle of the device), this is the one location this clock network can be driven from, e.g. by a ``<tap from="ROUTING" to="global_clk_switch_network.drive" .../>`` in ``<clock_routing>``.
    The ``tap`` switch point starts at ``(0, 0)`` and, because both ``xincr="1"`` and ``yincr="1"`` match the grid's own ``repeatx``/``repeaty``, repeats at *every* switch box in the grid, so any switch box can serve as a tap point out to another clock network or to block clock pins.

    .. arch:tag:: <clock_switch_grid metal_layer="string" startx="expr" starty="expr" repeatx="expr" repeaty="expr" chan_w="expr" switch_name="string" switch_block_type="{full | subset | wilton | universal | custom}" length="expr" directionality="{bidir | unidir}">

        :req_param metal_layer: A referenced metal layer that sets the unit resistance and capacitance of the wires between switch boxes.
        :req_param startx: The x grid location of the first (bottom-left-most) switch box. Value can be relative to the device size.
        :req_param starty: The y grid location of the first switch box. Value can be relative to the device size.
        :opt_param repeatx: The horizontal spacing, in grid columns, between switch boxes. Value can be relative to the device size. **Default:** ``W`` (device width).
        :opt_param repeaty: The vertical spacing, in grid rows, between switch boxes. Value can be relative to the device size. **Default:** ``H`` (device height).
        :req_param chan_w: The number of tracks per inter-switch-box wire. Must be even when ``directionality="unidir"``.
        :req_param switch_name: A reference to a pre-defined routing switch (see :ref:`arch_switches`) used for wire-to-wire connections within a switch box, and as the default drive/tap switch.
        :opt_param switch_block_type:
            How the wires incident to each switch box connect to one another.
            ``full`` connects every incident wire to every other incident wire.
            ``subset``, ``wilton``, and ``universal`` use the same built-in switch-block permutations as general routing (see :ref:`custom_switch_blocks`).
            ``custom`` uses one or more ``<switch_pattern>`` sub-elements (below) to assign a (possibly different) pattern per switch box location.
            **Default:** ``full``.
        :opt_param length:
            Wire length, in switch-box hops (not grid tiles), i.e. how many ``repeatx``/``repeaty`` pitches a wire spans before terminating at a switch box.
            A value greater than ``1`` lets wires skip over intermediate switch boxes without a wire-to-wire turn being available there (a ``<switch_point>`` may still tap into such a wire mid-span).
            **Default:** ``1`` (every wire spans exactly one switch-box pitch).
        :req_param directionality:
            ``bidir`` gives one RR node per track, enterable/exitable from either end.
            ``unidir`` gives each track a single flow direction, alternating by track parity, like general routing's unidirectional segments; requires an even ``chan_w``.

        .. arch:tag:: <switch_point type="{drive | tap}" name="string" xoffset="expr" yoffset="expr" xincr="expr" yincr="expr" switch_name="string">

            :req_param type:
                * ``drive`` -- A location where the clock switch grid can be driven by a routing switch or buffer.
                * ``tap`` -- A location where the clock switch grid can drive a routing switch or buffer to send a signal elsewhere.
            :req_param xoffset: X grid location of the switch point, relative to the switch grid's ``startx``.
            :req_param yoffset: Y grid location of the switch point, relative to the switch grid's ``starty``.
            :opt_param xincr: Repeats this tap point every ``xincr`` switch boxes in x, instead of at just one location. Only meaningful for ``tap`` points. **Default:** ``0`` (no repeat).
            :opt_param yincr: Repeats this tap point every ``yincr`` switch boxes in y, instead of at just one location. Only meaningful for ``tap`` points. **Default:** ``0`` (no repeat).
            :req_param switch_name: (Required only for ``drive`` points) A reference to a pre-defined routing switch (see :ref:`arch_switches`) used at the drive point.

            .. note::

                Unlike the rib/spine ``<switch_point>``, a location need not land exactly on a switch box: if exactly one of ``xoffset``/``yoffset`` is aligned to the switch-box lattice and the other falls strictly between two switch boxes, the point taps directly into the channel wire running between them instead of into a switch box hub.

        .. arch:tag:: <switch_pattern name="string" type="{full | subset | wilton | universal | custom}" location="{everywhere | xy_specified}" x="expr" y="expr" startx="expr" endx="expr" repeatx="expr" incrx="expr" starty="expr" endy="expr" repeaty="expr" incry="expr">

            Only used when the enclosing ``<clock_switch_grid>`` has ``switch_block_type="custom"``.
            Each switch box is matched against the enclosing ``<clock_switch_grid>``'s ``<switch_pattern>`` children in the order they are listed; the first pattern whose ``location`` covers that switch box is used, so a catch-all ``location="everywhere"`` pattern (if desired) should be listed last.

            :opt_param name: A name used only in error messages. **Default:** none.
            :req_param type: Same meaning as the enclosing ``<clock_switch_grid>``'s ``switch_block_type``, but scoped to just the switch boxes this pattern matches. When ``custom``, a ``<switchfuncs>`` child (the same grammar used by general routing's ``<switchblock>``, see :ref:`custom_switch_blocks`) supplies the turn permutation.
            :opt_param location:
                ``everywhere`` matches every switch box.
                ``xy_specified`` restricts this pattern to either a single ``(x, y)`` location or a rectangular region, using the same coordinate attributes as general routing's ``<switchblock_location type="XY_SPECIFIED">`` (see :ref:`custom_switch_blocks`).
                **Default:** ``everywhere``.
            :opt_param x: (Only meaningful when ``location="xy_specified"``) X coordinate of a single matched switch box. Leave unset (along with ``y``) to match a region instead. **Default:** unset.
            :opt_param y: (Only meaningful when ``location="xy_specified"``) Y coordinate of a single matched switch box. **Default:** unset.
            :opt_param startx: (Only meaningful when ``location="xy_specified"`` and ``x``/``y`` are unset) X coordinate of the first column of the matched region. **Default:** ``0``.
            :opt_param endx: X coordinate of the last column of the matched region. **Default:** ``W-1``.
            :opt_param repeatx: Horizontal repeat factor at which the region repeats across the grid. **Default:** ``0`` (the region does not repeat).
            :opt_param incrx: Horizontal stride within the region; only every ``incrx``-th column of the region is matched. **Default:** ``1``.
            :opt_param starty: Y coordinate of the first row of the matched region. **Default:** ``0``.
            :opt_param endy: Y coordinate of the last row of the matched region. **Default:** ``H-1``.
            :opt_param repeaty: Vertical repeat factor at which the region repeats across the grid. **Default:** ``0`` (the region does not repeat).
            :opt_param incry: Vertical stride within the region; only every ``incry``-th row of the region is matched. **Default:** ``1``.

Lastly the ``<clock_routing>`` element consists of a group of ``tap`` statements which separately describe the connectivity between clock-related routing resources (pin or wire).
The tap element and its attribute sare as follows:

.. arch:tag:: <tap from="string" to="string" locationx="expr" locationy="expr" switch="string" fc_val="float">

    :req_param from:
        The set of routing resources to make connections *from*.
        This can be either:
            * ``clock_name.tap_points_name``: A set of clock network ``tap``-type switchpoints. The format is clock network name, followed by the tap points name and delineated by a period (e.g. ``spine1.taps``), or
            * ``ROUTING``: a special literal which references a connection from general inter-block routing (at a location specified by ``locationx`` and ``locationy`` parameters), or
            * ``TILE.tile_name[hi:lo].port_name[hi:lo]``: a connection from a specific tile's port/pin range at the location specified by ``locationx``/``locationy`` (the ``[hi:lo]`` sub-tile/pin ranges are optional; omitting either uses the full range). Useful for driving a clock network from a dedicated block output pin (e.g. an IO pad) that has no general-purpose routing connection.
        Examples can be see in :ref:`clock_arch_example`.
    :req_param to:
        The set of routing resources to make connections *to*.
        Can be a unique name or special literal:
            * ``clock_name.drive_point_name``: A clock network ``drive``-type switchpoint. The format is clock network name, followed by the drive point name and delineated by a period (e.g. ``rib1.drive_point``).
            * ``CLOCK``: a special literal which describes connections from clock network tap points that supply the clock to clock pins on blocks at the tap locations; these are clock inputs are already specified on blocks (top-level ``<pb_type>``/``<tile>``) in the VTR architecture file.
        Examples can be see in :ref:`clock_arch_example`.
    :req_param switch: The routing switch (defined in ``<switches>``) used for this connection.
    :req_param fc_val:
        A decimal value between 0 and 1 representing the connection block flexibility between the connecting routing resources; a value of 0.5 for example means that only 50% of the switches necessary to connect all the matching tap and drive points would be implemented.
    :opt_param locationx:
        (Required when ``from`` is ``"ROUTING"`` or a ``TILE.*`` spec)
        The x grid location of the inter-block routing or tile.
    :opt_param locationy:
        (Required when ``from`` is ``"ROUTING"`` or a ``TILE.*`` spec)
        The y grid location of the inter-block routing or tile.

    .. note:: 
    
        A single ``<tap>`` statement may create multiple connections if either the of the ``from`` or ``to`` correspond to multiple routing resources.
        In such cases the ``fc_val`` can control how many connections are created.

    .. note::

        ``locationx`` and ``locationy`` describe an (x,y) grid location where all the wires passing this location source the source the clock network connection depending on the ``fc_val``

    .. note::

        For a ``TILE.*`` ``from``, if the referenced pin is placed on more than one side of the tile (per the block's ``pinlocations``), a connection is made from the pin on *every* side it occupies, with no preference given to any particular side. This differs from general-purpose routing's convention, where a pin's side determines which adjacent switch block it connects to (e.g. a pin on a tile's left side connects through the switch block of the tile to its left, rather than the tile's own switch block); no such side preference applies when driving a clock network from a ``TILE.*`` tap.

For more information you may wish to consult :cite:`mustafa_masc` which introduces the clock modeling language.

Power
-----
Additional power options are specified within the ``<architecture>`` level ``<power>`` section.

.. seealso:: See :ref:`power_estimation` for full documentation on how to perform power estimation.

.. arch:tag:: <local_interconnect C_wire="float" factor="float"/>

    :req_param C_wire: The local interconnect capacitance in Farads/Meter.
    :opt_param factor: The local interconnect scaling factor. **Default:** ``0.5``.

.. arch:tag:: <buffers logical_effort_factor="float"/>

    :req_param logical_effort_factor: **Default:** ``4``.

.. _direct_interconnect:

Direct Inter-block Connections
------------------------------

The content within the ``<directlist>`` tag consists of a group of ``<direct>`` tags.
The ``<direct>`` tag and its contents are described below.

.. note:: ``from_pin`` and ``to_pin`` only support big endian! For example, ``clb.out[8:0]``

.. arch:tag:: <direct name="string" from_pin="string" to_pin="string" x_offset="int" y_offset="int" z_offset="int" switch_name="string" from_side="{left|right|top|bottom}" to_side="{left|right|top|bottom}"/>

    :req_param name: is a unique alphanumeric string to name the connection.
    :req_param from_pin: pin of complex block that drives the connection.
    :req_param to_pin: pin of complex block that receives the connection.
    :req_param x_offset:  The x location of the receiving complex block relative to the driving complex block.
    :req_param y_offset: The y location of the receiving complex block relative to the driving complex block.
    :req_param z_offset: The z location of the receiving complex block relative to the driving complex block.
    :opt_param switch_name: The name of the ``<switch>`` from ``<switchlist>`` to be used for this direct connection.
        **Default:** switch with zero delay (i.e., short)
    :opt_param from_side: The associated from_pin's block side
    :opt_param to_side: The associated to_pin's block side

    Describes a dedicated connection between two complex block pins that skips general interconnect.
    This is useful for describing structures such as carry chains as well as adjacent neighbour connections.

    A direct exists at every grid location where the driving tile has a tile of the receiving type at the given offset.
    To remove its links across selected grid lines (e.g. clock-sector boundaries), use ``<direct_cut>`` in the layout (see :ref:`arch_direct_cut`).

    The ``from_side`` and ``to_side`` options can usually be left unspecified.
    However they can be used to explicitly control how direct connections to physically equivalent pins (which may appear on multiple sides) are handled.

**Example: Inter-tile connection**
Consider a carry chain where the ``cout`` of each CLB drives the ``cin`` of the CLB immediately below it, using the delay-less switch one would enter the following:

.. code-block:: xml

    <direct name="adder_carry" from_pin="clb.cout" to_pin="clb.cin" x_offset="0" y_offset="-1" z_offset="0"/>

**Example: Inner-tile feedback**

Consider a feedback connection where the ``out`` of each CLB drives the ``in`` of the CLB in the same location, using the connection block switch one would enter the following:

.. code-block:: xml

    <direct name="feedback" from_pin="clb.out" to_pin="clb.in" x_offset="0" y_offset="0" z_offset="0" switch_name="cb_mux"/>

**Example: Cross-sub-tile connection**

In this example, a tile ``cim8_1k`` is defined, under which there are two types of sub-tiles:

- ``mult_8``: the first sub-tile
- ``memory``: the second, and the third sub-tile

.. code-block:: xml

    <tile name="cim8_1k" height="2" area="396000">
      <sub_tile name="mult_8" capacity="1">
        <equivalent_sites>
          <site pb_type="mult_8" pin_mapping="direct"/>
        </equivalent_sites>
        <input name="a" num_pins="8"/>
        <input name="b" num_pins="8"/>
        <output name="out" num_pins="16"/>
        <fc in_type="frac" in_val="0.15" out_type="frac" out_val="0.10">
          <fc_override port_name="out" fc_type="frac" fc_val="0"/>
        </fc>
        <pinlocations pattern="custom">
          <loc side="left"/>
          <loc side="top"/>
          <loc side="right" yoffset="0">mult_8.a[0:2] mult_8.b[0:2] mult_8.out[0:5]</loc>
          <loc side="right" yoffset="1">mult_8.a[3:5] mult_8.b[3:5] mult_8.out[6:10]</loc>
          <loc side="bottom">mult_8.a[6:7] mult_8.b[6:7] mult_8.out[11:15]</loc>
        </pinlocations>
      </sub_tile>
      <sub_tile name="memory" capacity="2">
        <equivalent_sites>
          <site pb_type="memory"/>
        </equivalent_sites>
        <input name="waddr" num_pins="7"/>
        <input name="raddr" num_pins="7"/>
        <input name="data_in" num_pins="8"/>
        <input name="wen" num_pins="1"/>
        <input name="ren" num_pins="1"/>
        <output name="data_out" num_pins="8"/>
        <clock name="clk" num_pins="1"/>
        <fc in_type="frac" in_val="0.15" out_type="frac" out_val="0.10">
          <fc_override port_name="clk" fc_type="frac" fc_val="0"/>
          <fc_override port_name="data_in" fc_type="frac" fc_val="0"/>
        </fc>
        <pinlocations pattern="custom">
          <loc side="left" yoffset="0">memory.clk memory.waddr[0:0] memory.raddr[0:0] memory.data_in[0:0] memory.data_out[0:0]</loc>
          <loc side="left" yoffset="1">memory.waddr[1:1] memory.raddr[1:1] memory.data_in[1:1] memory.data_out[1:1]</loc>
          <loc side="top" yoffset="1">memory.waddr[2:2] memory.raddr[2:2] memory.data_in[2:2] memory.data_out[2:2] memory.waddr[3:3] memory.raddr[3:3] memory.data_in[3:3] memory.data_out[3:3]</loc>
          <loc side="right" yoffset="0">memory.waddr[4:4] memory.raddr[4:4] memory.data_in[4:4] memory.data_out[4:4]</loc>
          <loc side="right" yoffset="1">memory.waddr[5:5] memory.raddr[5:5] memory.data_in[5:5] memory.data_out[5:5]</loc>
          <loc side="bottom" yoffset="0">memory.wen memory.waddr[6:6] memory.raddr[6:6] memory.data_in[6:6] memory.data_out[6:6] memory.ren memory.data_in[7:7] memory.data_out[7:7]</loc>
        </pinlocations>
      </sub_tile>
    </tile>

As shown in :numref:`fig_example_subtile_direct_connection`, consider a connection where the ``out`` of a sub tile ``mult_8`` of tile ``cim8_1k`` drives the ``data_in`` of the sub tile ``memory`` of tile ``cim8_1k`` with an offset, using the delayless switch one would enter the following:

.. code-block:: xml

    <direct name="cim_direct0" from_pin="cim8_1k.out[7:0]" to_pin="cim8_1k.data_in[7:0]" x_offset="0" y_offset="0" z_offset="1"/>
    <direct name="cim_direct1" from_pin="cim8_1k.out[15:8]" to_pin="cim8_1k.data_in[7:0]" x_offset="0" y_offset="0" z_offset="2"/>

.. _fig_example_subtile_direct_connection:

.. figure:: ./example_subtile_direct_connection.png
   :width: 60%
   :alt: Example of direct connections across sub-tiles

   Example of direct connections across sub-tiles

.. _custom_switch_blocks:

Custom Switch Blocks
--------------------

The content under the ``<switchblocklist>`` tag consists of one or more ``<switchblock>`` tags that are used to specify connections between different segment types. An example is shown below:

    .. code-block:: xml

        <switchblocklist>
          <switchblock name="my_switchblock" type="unidir">
            <switchblock_location type="EVERYWHERE"/>
            <switchfuncs>
              <func type="lr" formula="t"/>
              <func type="lt" formula="W-t"/>
              <func type="lb" formula="W+t-1"/>
              <func type="rt" formula="W+t-1"/>
              <func type="br" formula="W-t-2"/>
              <func type="bt" formula="t"/>
              <func type="rl" formula="t"/>
              <func type="tl" formula="W-t"/>
              <func type="bl" formula="W+t-1"/>
              <func type="tr" formula="W+t-1"/>
              <func type="rb" formula="W-t-2"/>
              <func type="tb" formula="t"/>
            </switchfuncs>
            <wireconn from_type="l4" to_type="l4" from_switchpoint="0,1,2,3" to_switchpoint="0"/>
            <wireconn from_type="l8_global" to_type="l8_global" from_switchpoint="0,4"
                  to_switchpoint="0"/>
            <wireconn from_type="l8_global" to_type="l4" from_switchpoint="0,4"
                  to_switchpoint="0"/>
          </switchblock>

          <switchblock name="another_switch_block" type="unidir">
            ... another switch block description ...
          </switchblock>
        </switchblocklist>

This switch block format allows a user to specify mathematical permutation functions that describe how different types of segments (defined in the architecture file under the ``<segmentlist>`` tag) will connect to each other at different switch points.
The concept of a switch point is illustrated below for a length-4 unidirectional wire heading in the "left" direction.
The switch point at the start of the wire is given an index of 0 and is incremented by 1 at each subsequent switch block until the last switch point.
The last switch point has an index of 0 because it is shared between the end of the current segment and the start of the next one (similarly to how switch point 3 is shared by the two wire subsegments on each side).

.. figure:: switch_point_diagram.*

    Switch point diagram.

A collection of wire types and switch points defines a set of wires which will be connected to another set of wires with the specified permutation functions (the ‘sets’ of wires are defined using the ``<wireconn>`` tags).
This format allows for an abstract but very flexible way of specifying different switch block patterns.
For additional discussion on interconnect modeling see :cite:`petelin_masc`.
The full format is documented below.

**Overall Notes:**

#. The ``<sb type="pattern">`` tag on a wire segment (described under ``<segmentlist>``) is applied as a mask on the patterns created by this switch block format; anywhere along a wire’s length where a switch block has not been requested (set to 0 in this tag), no switches will be added.
#. You can specify multiple switchblock tags, and the switches described by the union of all those switch blocks will be created.

.. arch:tag:: <switchblock name="string" type="string">

    :req_param name: A unique alphanumeric string
    :req_param type: ``unidir`` or ``bidir``.
        A bidirectional switch block will implicitly mirror the specified permutation functions – e.g. if a permutation function of type ``lr`` (function used to connect wires from the left to the right side of a switch block) has been specified, a reverse permutation function of type ``rl`` (right-to-left) is automatically assumed.
        A unidirectional switch block makes no such implicit assumptions.
        The type of switch block must match the directionality of the segments defined under the ``<segmentlist>`` node.

    ``<switchblock>`` is the top-level XML node used to describe connections between different segment types.

    Each ``<switchblock>`` must contain exactly one ``<switchblock_location>`` tag and exactly one ``<switchfuncs>`` tag.

.. arch:tag:: <switchblock_location type="string"/>

    :required: Yes

    :req_param type:
        Can be one of the following strings:

        * ``EVERYWHERE`` – at each switch block of the FPGA
        * ``PERIMETER`` – at each perimeter switch block (x-directed and/or y-directed channel segments may terminate here)
        * ``CORNER`` – only at the corner switch blocks (both x and y-directed channels terminate here)
        * ``FRINGE`` – same as PERIMETER but excludes corners
        * ``CORE`` – everywhere but the perimeter
        * ``XY_SPECIFIED`` – only at one or more explicitly specified grid locations, rows/columns, or regions

    Sets the location on the FPGA where the connections described by this switch block will be instantiated.

    **Explicitly specified locations** (``type="XY_SPECIFIED"``)

    When the type is ``XY_SPECIFIED``, the switch block is instantiated only at the grid locations selected by the additional
    coordinate attributes. All coordinate attributes are evaluated as formulas which may reference the variables ``W`` and ``H``,
    denoting the device grid width and height respectively (e.g. ``endx="W-1"``).

    .. note:: ``XY_SPECIFIED`` requires a fixed device layout (a named ``<fixed_layout>``); it is not supported with an ``auto`` layout, since the grid dimensions must be known when the architecture is parsed.

    There are three ways to select locations:

    #. **A single switch block** – specify both ``x`` and ``y``. The switch block is created only at grid location ``(x, y)``.

    #. **An entire row or column** – specify one coordinate and set the other to ``-1`` for the entire row or column.

        * ``x="C" y="-1"`` applies the switch block to the entire column at ``x = C`` (all rows).
        * ``x="-1" y="R"`` applies the switch block to the entire row at ``y = R`` (all columns).

    #. **A region** – specify one rectangular region (optionally repeating) with the attributes below.

    :opt_param startx:
        X coordinate of the first column of the region. Default: ``0``.

    :opt_param endx:
        X coordinate of the last column of the region. Default: ``W-1``.

    :opt_param starty:
        Y coordinate of the first row of the region. Default: ``0``.

    :opt_param endy:
        Y coordinate of the last row of the region. Default: ``H-1``.

    :opt_param repeatx:
        Horizontal repeat factor at which the region repeats across the grid. Default: ``0`` (the region does not repeat).

    :opt_param repeaty:
        Vertical repeat factor at which the region repeats across the grid. Default: ``0`` (the region does not repeat).

    :opt_param incrx:
        Horizontal stride within the region; only every ``incrx``-th column of the region receives the switch block. Default: ``1``.

    :opt_param incry:
        Vertical stride within the region; only every ``incry``-th row of the region receives the switch block. Default: ``1``.

    .. note:: If either ``x`` or ``y`` is specified (i.e. not ``-1``), the region attributes are ignored.

    The following examples all use ``type="XY_SPECIFIED"``:

    .. code-block:: xml

        <!-- A single switch block at grid location (4, 7) -->
        <switchblock_location type="XY_SPECIFIED" x="4" y="7"/>

        <!-- The entire column at x = 1 (all rows) -->
        <switchblock_location type="XY_SPECIFIED" x="1" y="-1"/>

        <!-- The entire row at y = 1 (all columns) -->
        <switchblock_location type="XY_SPECIFIED" x="-1" y="1"/>

        <!-- Columns 2, 5, 8, ... (a one-column-wide region repeating every 3 columns), for all rows -->
        <switchblock_location type="XY_SPECIFIED" startx="2" endx="2" repeatx="3"/>

.. arch:tag:: <switchfuncs>

    :required: Yes

    The switchfuncs XML node contains one or more ``<func>`` entries that specify the permutation functions with which different switch block sides should be connected, as described below.
    At least one ``<func>`` entry must be present.

.. arch:tag:: <func type="string" formula="string"/>


    :req_param type:
        Specifies which switch block sides this function should connect.
        With the switch block sides being left, top, right and bottom, the allowed entries are one of {``lt``, ``lr``, ``lb``, ``tr``, ``tb``, ``tl``, ``rb``, ``rl``, ``rt``, ``bl``, ``bt``, ``br``} where ``lt`` means that the specified permutation formula will be used to connect the left-top sides of the switch block.

        .. note:: In a bidirectional architecture the reverse connection is implicit.

    :req_param formula:
        Specifies the mathematical permutation function that determines the pattern with which the source/destination sets of wires (defined using the <wireconn> entries) at the two switch block sides will be connected.
        For example, ``W-t`` specifies a connection where the ``t``’th wire in the source set will connect to the ``W-t`` wire in the destination set where ``W`` is the number of wires in the destination set and the formula is implicitly treated as modulo ``W``.

        Special characters that can be used in a formula are:

        * ``t`` -- the index of a wire in the source set
        * ``W`` -- the number of wires in the destination set (which is not necessarily the total number of wires in the channel)

        The operators that can be used in the formula are:

        * Addition (``+``)
        * Subtraction (``-``)
        * Multiplication (``*``)
        * Division (``/``)
        * Brackets ``(`` and ``)`` are allowed and spaces are ignored.

    Defined under the ``<switchfuncs>`` XML node, one or more ``<func...>`` entries is used to specify permutation functions that connect different sides of a switch block.


.. arch:tag:: <wireconn num_conns="expr" from_type="string, string, string, ..." to_type="string, string, string, ..." from_switchpoint="int, int, int, ..." to_switchpoint="int, int, int, ..." from_order="{fixed | shuffled}" to_order="{fixed | shuffled}" switch_override="string" side="string"/>

    :req_param num_conns:
        Specifies how many connections should be created between the from_type/from_switchpoint set and the to_type/to_switchpoint set.
        The value of this parameter is an expression which is evaluated when the switch block is constructed.

        The expression can be a single number or formula using the variables:

        * ``from`` -- The number of switchblock edges equal to the 'from' set size.

            This ensures that each element in the 'from' set is connected to an element of the 'to' set.
            However it may leave some elements of the 'to' set either multiply-connected or disconnected.

            .. figure:: wireconn_num_conns_type_from.*
                :width: 100%

        * ``to`` -- The number of switchblock edges equal to the 'to' set size.

            This ensures that each element of the 'to' set is connected to precisely one element of the 'from' set.
            However it may leave some elements of the 'from' set either multiply-connected or disconnected.

            .. figure:: wireconn_num_conns_type_to.*
                :width: 100%

        Examples:

        * ``min(from,to)`` --  Creates number of switchblock edges equal to the minimum of the 'from' and 'to' set sizes.

            This ensures *no* element of the 'from' or 'to' sets is connected to multiple elements in the opposing set.
            However it may leave some elements in the larger set disconnected.

            .. figure:: wireconn_num_conns_type_min.*
                :width: 100%

        * ``max(from,to)`` -- Creates number of switchblock edges equal to the maximum of the 'from' and 'to' set sizes.

            This ensures *all* elements of the 'from' or 'to' sets are connected to at least one element in the opposing set.
            However some elements in the smaller set may be multiply-connected.

            .. figure:: wireconn_num_conns_type_max.*
                :width: 100%

        * ``3*to`` -- Creates number of switchblock edges equal to three times the 'to' set sizes.

    :req_param from_type:
        A comma-separated list of segment names that defines which segment types will be a source of a connection.
        The segment names specified must match the names of the segments defined under the ``<segmentlist>`` XML node.
        When multiple segment types are listed, each type shares the same ``from_switchpoint`` values, and the overall source set is the union of all (type, switchpoint) pairs.
        Required if no ``<from>`` or ``<to>`` nodes are specified within the ``<wireconn>``.

    :req_param to_type:
        A comma-separated list of segment names that defines which segment types will be the destination of the connections specified.
        Each segment name must match an entry in the ``<segmentlist>`` XML node.
        When multiple segment types are listed, each type shares the same ``to_switchpoint`` values, and the overall destination set is the union of all (type, switchpoint) pairs.
        Required if no ``<from>`` or ``<to>`` nodes are specified within the ``<wireconn>``.

    :req_param from_switchpoint:
        A comma-separated list of integers that defines which switchpoints will be a source of a connection.
        Required if no ``<from>`` or ``<to>`` nodes are specified within the ``<wireconn>``.

    :req_param to_switchpoint:
        A comma-separated list of integers that defines which switchpoints will be the destination of the connections specified.
        Required if no ``<from>`` or ``<to>`` nodes are specified within the ``<wireconn>``.

        .. note:: In a unidirectional architecture wires can only be driven at their start point so ``to_switchpoint="0"`` is the only legal specification in this case.

    :opt_param from_order:
        Specifies the order in which ``from_switchpoint`` s are selected when creating edges.

        * ``fixed`` -- Switchpoints are selected in the order specified

            This is useful to specify a preference for connecting to specific switchpoints.
            For example,

            .. code-block:: xml

                <wireconn num_conns="1*to" from_type="L16" from_switchpoint="0,12,8,4" from_order="fixed" to_type="L4" to_switchpoint="0"/>

            specifies L4 wires should be connected first to L16 at switchpoint 0, then at switchpoints 12, 8, and 4.
            This is primarily useful when we want to ensure that some switchpoints are 'used-up' first.


        * ``shuffled`` -- Switchpoints are selected in a (randomly) shuffled order

            This is useful to ensure a diverse set of switchpoints are used.
            For example,

            .. code-block:: xml

                <wireconn num_conns="1*to" from_type="L4" from_switchpoint="0,1,2,3" from_order="shuffled" to_type="L4" to_switchpoint="0"/>

            specifies L4 wires should be connected to other L4 wires at any of switchpoints 0, 1, 2, or 3.
            Shuffling the switchpoints is useful if one of the sets (e.g. from L4's) is much larger than the other (e.g. to L4's), and we wish to ensure a variety of switchpoints from the larger set are used.

        **Default:** ``shuffled``


    :opt_param to_order:
        Specifies the order in which ``to_switchpoint``s are selected when creating edges.

        .. note:: See ``from_order`` for value descriptions.

        **Default:** ``shuffled``

    :opt_param switch_override:

        Specifies the name of a switch to be used to override the wire_switch of the segments in the ``to`` set. 
        Can be used to create switch patterns where different switches are used for different types of connections. 
        By using a zero-delay and zero-resistance switch one can also create T and L shaped wire segments.
        
        **Default:** If no override is specified, the usual wire_switch that drives the ``to`` wire will be used. 
    
    :opt_param side:
       Specifies the sides that connections are gathered from or scattered to. Valid sides are right, left, top and bottom and are represented by characters 'r', 'l', 't' and 'b'.
       For example, to select connections from right, left and bottom set this attribute to "rlb". Note that this attribute is used only for :ref:`scatter_gather_patterns` and does not do anything for other usages of this tag. 

    .. arch:tag:: <from type="string" switchpoint="int, int, int, ..." filter="string"/>

        :req_param type:

            The name of a segment specified in the ``<segmentlist>``.

        :req_param switchpoint:

            A comma-separated list of integers that defines switchpoints.

        :opt_param filter:

            Specifies a formula that selects which wires of this tag are used.
            The formula is evaluated once for each wire that matches ``type`` and ``switchpoint``, and the wire is kept if the result is not 0.
            It uses two variables, which only refer to the wires of this tag (before filtering), and not to those of other ``<from>`` or ``<to>`` tags:

            * ``t``: the index of the wire. Wires are ordered by switchpoint, in the order listed in ``switchpoint``, and then by their position in the channel.
            * ``W``: the number of wires.

            .. note:: ``W`` is different in the ``<func>`` formulas, where it is the size of the whole destination set.

            Each ``<from>`` and ``<to>`` tag can have its own filter.
            Filters are applied before the sets are ordered according to ``from_order`` and ``to_order``, so they can be used with both ``fixed`` and ``shuffled``.
            The source and destination sets then only contain the kept wires, indexed from 0.
            ``from`` and ``to`` in ``num_conns``, and ``t`` and ``W`` in the ``<func>`` formulas, refer to these filtered sets.
            If either set is empty after filtering, no connections are made.

            For example,

            .. code-block:: xml

                <wireconn num_conns="from" from_order="fixed" to_order="fixed">
                    <from type="L16" switchpoint="0" filter="t &lt; W/2"/>
                    <from type="L4" switchpoint="0" filter="t%4==1 || t%4==2"/>
                    <to type="L4" switchpoint="0"/>
                </wireconn>

            uses the first half of the L16 wires, followed by L4 wires 1, 2, 5, 6, 9, 10, ..., as the source set.

            The operators that can be used in the formula are listed below, from highest to lowest precedence (the same order as in C):

            * Multiplication (``*``), division (``/``) and modulo (``%``)
            * Addition (``+``) and subtraction (``-``)
            * Comparisons (``<``, ``>``, ``<=``, ``>=``)
            * Equality (``==``). There is no ``!=`` operator.
            * Logical and (``&&``)
            * Logical or (``||``)

            Operators of equal precedence are evaluated left to right. Brackets ``(`` and ``)`` can be used to change the order.
            In XML, ``<`` must be written as ``&lt;`` and ``&&`` as ``&amp;&amp;``.

            The filter applies to all the ``<func>`` entries of the switch block. To filter some of them differently, use a separate ``<switchblock>`` for each filter.

            At switch blocks on the device perimeter, every wire on a side whose channel ends at the device edge starts or ends there, so it is at switchpoint 0 (wires on the other sides pass through as usual).
            A tag can therefore match more, fewer or even no wires on such a side (for example, if it only uses ``switchpoint="1"``), and ``t`` selects different wires than in the core (as for ``<func>`` formulas).
            To use a different pattern there, give the core and the perimeter their own ``<switchblock>``, with ``<switchblock_location type="CORE"/>`` and ``<switchblock_location type="PERIMETER"/>``.
            A ``PERIMETER`` switch block added next to an ``EVERYWHERE`` one adds its connections to those of the ``EVERYWHERE`` one: it does not replace them.

            The filter only limits the connections made by its own ``<wireconn>``.
            A wire that the filter drops can still be connected through other ``<wireconn>`` or ``<switchblock>`` entries, and at ``horizontal_short``, ``vertical_short`` and ``straight_short`` switch block locations (see ``<sb_loc>``), where same-track electrical shorts are made instead of the custom switch block connections.

            In a bidirectional switch block, each connection between the filtered sets is also made in the reverse direction.
            The filters are not evaluated again for the reverse direction.

            .. note:: ``filter`` must not be empty, and is not supported in :ref:`scatter_gather_patterns`. It is only available on ``<from>`` and ``<to>`` tags, not with the ``from_type``/``to_type`` attributes of ``<wireconn>``.

            **Default:** All wires that match ``type`` and ``switchpoint`` are used.

        Specifies a subset of *source* wire switchpoints.

        This tag can be specified multiple times.
        The surrounding ``<wireconn>``'s source set is the union of all contained ``<from>`` tags.

        .. note::
            ``<from>`` sub-tags and the ``from_type``/``from_switchpoint`` attributes are mutually exclusive on a given ``<wireconn>``.
            If ``<from>`` sub-tags are present, the ``from_type`` and ``from_switchpoint`` attributes are ignored.
            Use sub-tags when you need to filter the wires or to specify different switchpoints for different segment types; use attributes when all types share the same switchpoints.

    .. arch:tag:: <to type="string" switchpoint="int, int, int, ..." filter="string"/>

        Specifies a subset of *destination* wire switchpoints.

        This tag can be specified multiple times.
        The surrounding ``<wireconn>``'s destination set is the union of all contained ``<to>`` tags.

        .. note:: In a unidirectional architecture wires can only be driven at their start point, so ``switchpoint="0"`` is the only legal specification for ``<to>`` in this case.

        .. note::
            ``<to>`` sub-tags and the ``to_type``/``to_switchpoint`` attributes are mutually exclusive on a given ``<wireconn>``.
            If ``<to>`` sub-tags are present, the ``to_type`` and ``to_switchpoint`` attributes are ignored.

        .. seealso:: ``<from>`` for attribute descriptions.


    As an example, consider the following ``<wireconn>`` specification:

    .. code-block:: xml

        <wireconn num_conns_type="to"/>
            <from type="L4" switchpoint="0,1,2,3"/>
            <from type="L16" switchpoint="0,4,8,12"/>
            <to type="L4" switchpoint="0"/>
        </wireconn>

    This specifies that the 'from' set is the union of L4 switchpoints 0, 1, 2 and 3; and L16 switchpoints 0, 4, 8 and 12.
    The 'to' set is all L4 switchpoint 0's.
    Note that since different switchpoints are selected from different segment types it is not possible to specify this without using ``<from>`` sub-tags.


.. _scatter_gather_patterns:

Scatter-Gather Patterns
---------------------

The content under the ``<scatter_gather_list>`` tag consists of one or more ``<sg_pattern>`` tags that are used to specify a scatter-gather pattern.
Scatter-gather patterns can be used to specify multi-level switch patterns, rather than the direct wire-to-wire switch patterns of conventional switch blocks.
These additional switches, wires and/or muxes will be added to the architecture, augmenting wires created using segment specifications and switches created using switch box specifications.
The number of additional wires or muxes created by scatter-gather specifications may be fixed or given by a formula in the routing channel width ``W`` (e.g. in ``<sg_location>`` or ``<interdie_wire>`` ``num`` attributes).

.. figure:: scatter_gather_images/scattergather_diagram.svg

    Overview of how scatter-gather patterns work. First, connections from a switchblock location are selected according to the specification.
    These selected connection are then muxed and passed through the scatter-gather node, which is typically a wire segment. The scatter-gather node then fans out or scatters in another switchblock location.

When instantiated, a scatter-gather pattern gathers connections from a switchblock and passes the connection through a multiplexer and the scatter-gather node which is typically a wire segment, then scatters or fans out somewhere else in the device. These patterns can be used to define 3D switchblocks.

.. note:: Scatter-gather patterns, including local patterns, are only supported by the default RR graph generator.
    Using them with the tileable RR graph generator (a ``tileable="true"`` layout with unidirectional segments), which the CRR flow also uses, is an error.

.. note:: For inter-layer scatter-gather links (``z_offset`` != 0), VPR skips instantiation when either the gather or scatter endpoint has a short switchblock type (``horizontal_short``, ``vertical_short``, or ``straight_short``).
    This models regions such as TSV holes reserved for power delivery, where inter-layer connectivity is not feasible.
    As a result, some scatter-gather links specified by ``<sg_location>`` tags are ignored at those grid locations even though they match the specified region.

An example is shown below:

    .. code-block:: xml

        <scatter_gather_list>
            <sg_pattern name="name" type="unidir">
                <gather>
                    <!-- Gather 30 connections from the 0, 4, 8 or 12 position of L16 wires of all four sides of a switchblock location -->
                    <wireconn num_conns="30" from_type="L16" from_switchpoint="0,12,8,4" side="rltb"/> 
                </gather>

                <scatter>
                    <!-- Scatter 30 connections to the starting position of L16 wires of all four sides of a switchblock location -->
                    <wireconn num_conns="30" to_type="L16" to_switchpoint="0" side="rtlb"/>
                </scatter>
                
                <sg_link_list>
                    <!-- Link going up one layer, using the '3D_SB_MUX' multiplexer to gather connections from the bottom layer and using the 'TSV' node/wire to move up one layer -->
                    <sg_link name="L_UP" z_offset="1" x_offset="0" y_offset="0" mux="3D_SB_MUX" seg_type="TSV"/> 
                    <!-- Same as above but moving one layer down -->
                    <sg_link name="L_DOWN" z_offset="-1" mux="3D_SB_MUX" seg_type="TSV"/>
                </sg_link_list>
                
                <!-- Instantiate 10 'L_UP' sg_links per switchblock location everywhere on the device -->
                <sg_location type="EVERYWHERE" num="10" sg_link_name="L_UP"/>
                <!-- Instantiate 10 'L_DOWN' sg_links per switchblock location everywhere on the device -->
                <sg_location type="EVERYWHERE" num="10" sg_link_name="L_DOWN"/>
            </sg_pattern>

            <sg_pattern name="interposer_conn_sg" type="bidir">
                ... <!-- Another scatter-gather pattern specification -->
            </sg_pattern>
        </scatter_gather_list>

.. arch:tag:: <sg_pattern name="string" type={unidir|bidir}>

    :req_param name: A unique alphanumeric string

    :req_param type: Directionality of the scatter-gather connection

        * ``unidir``: Added connections are unidirectional; all the gather connections are combined in a mux that then drives the scatter-gather node which in turn drives the wires specified in the scatter specification.

        * ``bidir``: The gather and scatter connections are mirrored; the same scatter pattern is implemented at each end of the scatter-gather pattern. This implies the two muxes driving the scatter-gather node can have their outputs tri-state buffered. 

.. arch:tag:: <gather>

    Contains a ``<wireconn>`` tag specifying how the fan-in or gather connections are selected. See ``wireconn`` for the relevant specification.
    This ``<wireconn>`` tag supports an additioinal ``side`` attribute which selects the sides that connections are gathered from (e.g. ``side="rltb"`` means that connections are gathered from the right, left, top, and bottom sides of the switch block).

.. arch:tag:: <scatter>

    Contains a ``<wireconn>`` tag specifying how the fan-out or scatter connections are selected. See ``wireconn`` for the relevant specification.
    This ``<wireconn>`` tag supports an additioinal ``side`` attribute which selects the sides that connections are scattered to (e.g. ``side="rltb"`` means that connections are scattered to the right, left, top, and bottom sides of the switch block).

.. arch:tag:: <sg_link_list>

    Contains one or more ``<sg_link>`` tags specifying how the gather and scatter locations are connected (i.e. defines the used mux and scatter-gather node).
    
    .. note:: ``<sg_link>`` tags are not instantiations of the pattern and would not result in any changes to the device. Instead, the ``<sg_location>`` tag instantiates the pattern and selects one of the ``<sg_link>`` tags to be used for the instantiation.

.. arch:tag:: <sg_link  name="string" x_offset="int" y_offset="int" z_offset="int" mux="string" seg_type="string">

    :req_param name: A unique alphanumeric string

    :req_param mux: Name of the multiplexer used to gather connections

    :opt_param seg_type: Name of the segment used to connect the gather and scatter locations (i.e. the type of the scatter-gather node).
        Required if any offset is non-zero; not allowed if all offsets are zero (see :ref:`local_scatter_gather_patterns`).

    :opt_param x_offset: Offset of the scatter relative to the gather in the x-axis

    :opt_param y_offset: Offset of the scatter relative to the gather in the y-axis

    :opt_param z_offset: Offset of the scatter relative to the gather in the z-axis

    .. note:: Only one of the offset fields for the sg_link tag should be set. The magnitude of the offset will generally be chosen by the architecture file creator to match the length of the sg_link segment type.
        Alternatively, all offsets may be zero, which makes the pattern local (see :ref:`local_scatter_gather_patterns`).

.. arch:tag:: <sg_location type="string" num="expr" sg_link_name="string">

    Instantiates the scatter-gather pattern with the specified sg_link.

    :req_param num: Number of scatter-gather instances per matching location (e.g. per switch block). May be an integer or a formula; the variable ``W`` denotes the routing channel width when the expression is evaluated. It must not be negative.

    :req_param sg_link_name: Name of the ``sg_link`` used in the instantiation. It must be the name of one of the ``<sg_link>`` tags of the pattern.

    :req_param type: Can be one of the following strings:
        * ``EVERYWHERE`` – at each switch block of the FPGA
        * ``PERIMETER`` – at each perimeter switch block (x-directed and/or y-directed channel segments may terminate here)
        * ``CORNER`` – only at the corner switch blocks (both x and y-directed channels terminate here)
        * ``FRINGE`` – same as PERIMETER but excludes corners
        * ``CORE`` – everywhere but the perimeter
    Sets the location on the FPGA where the connections described by this scatter-gather pattern be instantiated.

    The ``tile``, ``distribution``, ``width_offset`` and ``height_offset`` attributes are only allowed in local patterns (see :ref:`local_scatter_gather_patterns`).

.. _local_scatter_gather_patterns:

Local Scatter-Gather Patterns
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

A scatter-gather pattern whose ``<sg_link>`` offsets are all zero is a *local* pattern.
Instead of a wire between two switch blocks, each instance of a local pattern is a routing multiplexer inside a tile: an RR node of type ``MUX`` whose inputs and output are at the same grid location.
Local muxes can gather from routing wires, from output pins of the tile and from other local muxes, and can scatter to routing wires and to input pins of the tile.
They can therefore model hierarchical routing muxes, such as muxes that feed wire drivers and the input pins of a logic block and that are themselves fed by other muxes of the same kind.

A local mux adds no routing track and does not change the channel width.
An edge from a local mux to a wire adds one input to the mux that already drives that wire.
Local muxes add to the connections made by switch blocks and ``Fc``; they do not replace them.

An example is shown below:

    .. code-block:: xml

        <scatter_gather_list>
            <!-- Level-1 local muxes: gather from wires and block outputs, drive wires and block inputs -->
            <sg_pattern name="r0_l1" type="unidir">
                <gather>
                    <wireconn num_conns="4" from_type="H2,H10" from_switchpoint="0,1" side="lr"/>
                    <pinconn num_conns="2" from_pin="lab.O"/>
                </gather>
                <scatter>
                    <wireconn num_conns="3" to_type="H2,V4" to_switchpoint="0" side="lrtb"/>
                    <pinconn num_conns="2" to_pin="lab.I" switch_override="lab_line_mux"/>
                </scatter>
                <sg_link_list>
                    <sg_link name="local" mux="r0_mux"/>
                </sg_link_list>
                <sg_location type="EVERYWHERE" tile="lab" num="32" sg_link_name="local"/>
            </sg_pattern>

            <!-- Level-2 local muxes: gather from level-1 muxes, from other level-2 muxes and from wires -->
            <sg_pattern name="r0_l2" type="unidir">
                <gather>
                    <sgconn num_conns="3" from_sg="r0_l1"/>
                    <sgconn num_conns="1" from_sg="r0_l2"/>
                    <wireconn num_conns="2" from_type="H10" from_switchpoint="0" side="lr"/>
                </gather>
                <scatter>
                    <wireconn num_conns="2" to_type="H10,V4" to_switchpoint="0" side="lrtb"/>
                </scatter>
                <sg_link_list>
                    <sg_link name="local" mux="r0_mux"/>
                </sg_link_list>
                <sg_location type="EVERYWHERE" tile="lab" num="8" sg_link_name="local"/>
            </sg_pattern>
        </scatter_gather_list>

A local pattern differs from other patterns as follows:

* Its type must be ``unidir``, and all of its ``<sg_link>`` tags must have zero offsets. A ``<sg_link>`` of a local pattern must set ``mux`` (the switch of the edges into the local mux) and must not set ``seg_type``.
* ``<gather>`` contains one or more ``<wireconn>``, ``<pinconn>`` and ``<sgconn>`` tags, and ``<scatter>`` contains one or more ``<wireconn>`` and ``<pinconn>`` tags. Each tag adds ``num_conns`` connections to each local mux, so a local mux's fan-in is the sum over the tags of its ``<gather>``.
* ``<wireconn>`` selects wires at the switch block of the mux's grid location with the same attributes as in the non-local patterns (types, switchpoints and sides). It also accepts the ``switch_override`` attribute.
* The ``num_conns`` of its ``<wireconn>``, ``<pinconn>`` and ``<sgconn>`` tags is an integer or a formula in ``W`` (the channel width). The ``from`` and ``to`` variables of non-local patterns are not defined, and using them is an error.
* Each ``<sg_location>`` must set ``tile``.

.. arch:tag:: <pinconn num_conns="expr" from_pin="string" to_pin="string" switch_override="string"/>

    Connects local muxes to pins of the tile they are in. Only allowed in local patterns.

    :req_param num_conns: Number of pins each local mux connects to. May be an integer or a formula in ``W``. Capped to the number of pins.

    :opt_param from_pin: In ``<gather>`` (required there): the output pins that drive the local muxes, as ``tile.port`` or ``tile.port[msb:lsb]``.

    :opt_param to_pin: In ``<scatter>`` (required there): the input pins driven by the local muxes, in the same form.

    :opt_param switch_override: Name of the switch used for the edges. Required in ``<scatter>``. In ``<gather>``, the default is the ``mux`` of the ``<sg_link>``.

    The tile must be the ``tile`` of at least one ``<sg_location>`` of the pattern.
    If the tile has several sub tiles, or a sub tile with a capacity larger than one, the pins of the first sub tile instance with the port are used.

.. arch:tag:: <sgconn num_conns="expr" from_sg="string" switch_override="string"/>

    Connects local muxes of another local pattern (or of the same pattern) at the same grid location to the local muxes of this pattern. Only allowed in the ``<gather>`` of a local pattern.

    :req_param num_conns: Number of local muxes of ``from_sg`` that drive each local mux of this pattern. May be an integer or a formula in ``W``.

    :req_param from_sg: Name of a local pattern. May be the name of this pattern; a local mux is never connected to itself.

    :opt_param switch_override: Name of the switch used for the edges. The default is the ``mux`` of the ``<sg_link>``.

.. arch:tag:: <sg_location type="string" tile="string" num="expr" sg_link_name="string" distribution="{rotate|shuffle|replicate}" width_offset="int" height_offset="int"/>

    The ``<sg_location>`` tag of a local pattern. ``type``, ``num`` and ``sg_link_name`` are as above.

    :req_param tile: Name of a physical tile type. ``num`` local muxes are created at each matching grid location covered by a tile of this type.

    :opt_param distribution: How the local muxes created at a location share the candidates (wires, pins or local muxes) of each ``<gather>`` and ``<scatter>`` tag:

        * ``rotate`` (default): consecutive local muxes take consecutive groups of ``num_conns`` candidates, wrapping around at the end. When there are enough local muxes, every candidate is used and use counts differ by at most one.
        * ``shuffle``: each local mux takes ``num_conns`` candidates chosen at random, independently of the other local muxes.
        * ``replicate``: every local mux takes the same ``num_conns`` candidates (as in non-local scatter gather). Not allowed if the pattern gathers from itself.

    In a tile larger than one grid location, the local muxes at all of its locations share the tile's pins as if they were at one location: with ``rotate``, the muxes at a location continue with the pins after those of the muxes at the previous locations of the tile (row by row from the tile's root), and with ``shuffle``, their random choices continue from those of the previous locations.
    Every tile of the same type connects its local muxes to the same pins.

    **Default:** ``rotate``

    :opt_param width_offset: For tiles wider than one grid location: only create local muxes at grid locations at this horizontal offset from the tile's root. **Default:** every location the tile covers.

    :opt_param height_offset: As ``width_offset``, for the vertical offset.

    The candidates of each tag are put in a random order before they are shared. The random choices depend only on the pattern, the ``<sg_location>``, the tag and the tile type, not on the grid location.
    So tiles of the same type make the same choices, except where they have different candidates (e.g. at the edge of the device, where some channels are missing).

.. _arch_metadata:

Architecture metadata
---------------------

Architecture metadata enables tagging of architecture or routing graph
information that exists outside of the normal VPR flow (e.g. pack, place,
route, etc).  For example this could be used to enable bitstream generation by
tagging routing edges and pb_type features.

The metadata will not be used by the vpr executable, but can be leveraged by
new tools using the libvpr library.  These new tools can access the metadata
on the various VPR internal data structures.

To enable tagging of architecture structures with metadata, the ``<metadata>``
tag can be inserted under the following XML tags:

* ``<pb_type>``
* Any tag under ``<interconnect>`` (``<direct>``, ``<mux>``, etc).
* ``<mode>``
* Any grid location type (``<perimeter>``, ``<fill>``, ``<corners>``, ``<single>``, ``<col>``, ``<row>``, ``<region>``)

.. arch:tag:: <metadata>

Specifies the root of a metadata block.  Can have 0 or more ``<meta>`` Children.

.. arch:tag:: <meta name="string" >

    :req_param name: Key name of this metadata value.

Specifies a value within a metadata block.  The name is a key
for looking up the value contained within the ``<meta>`` tag.  Keys can be
repeated, and will be stored in a vector in order of occurrence.

The value of the ``<meta>`` is the text in the block. Both the ``name`` and
``<meta>`` value will be stored as a string.  XML children are not supported
in the ``<meta>`` tag.

Example of a metadata block with 2 keys:

    .. code-block:: xml

      <metadata>
        <meta name="some_key">Some value</meta>
        <meta name="other key!">Other value!</meta>
      </metadata>

.. _openfpga_arch_syntax:

Additional Syntax for Tileable Architecture
-------------------------------------------

When tileable architecture is enabled, the following options are available in the architecture file:

Layout
~~~~~~

``<layout>`` may include additioinal attributes to enable tileable routing resource graph generation

.. option:: tileable="<bool>"

  Turn ``on``/ ``off`` the tileable routing resource graph generator.
  
  The tileable routing architecture can minimize the number of unique modules in FPGA fabric to be physically implemented.

  Technical details can be found in :cite:`XTang_FPT_2019`. 

  .. note:: It is strongly recommended to enable the tileable routing architecture when you want to PnR large FPGA fabrics, which can effectively reduce the runtime.

.. option:: through_channel="<bool>"
  
  Allow routing channels to pass through multi-width and multi-height programmable blocks. This is mainly used in heterogeneous FPGAs to increase routability, as illustrated in :numref:`fig_thru_channel`.
  By default, it is ``false``.

  .. _fig_thru_channel:
  
  .. figure:: thru_channel.png
     :width: 100%
     :alt: Impact of through channel
  
     Impact on routing architecture when through channel in multi-width and multi-height programmable blocks: (a) disabled; (b) enabled.

  .. warning:: Do NOT enable ``through_channel`` if you are not using the tileable routing resource graph generator!
  
  .. warning:: You cannot use ``spread`` pin location for the ``height > 1`` or ``width >1`` tiles when using the tileable routing resource graph. Otherwise, it will cause undriven pins in your device!!!

.. option:: shrink_boundary="<bool>"
  
  Remove all the routing wires in empty regions. This is mainly used in non-rectangular FPGAs to avoid redundant routing wires in blank area, as illustrated in :numref:`fig_shrink_boundary`.
  By default, it is ``false``.

  .. _fig_shrink_boundary:
  
  .. figure:: shrink_boundary.png
     :width: 100%
     :alt: Impact of shrink boundary
  
     Impact on routing architecture when shrink-boundary: (a) disabled; (b) enabled.

  .. warning:: Do NOT enable ``shrink_boundary`` if you are not using the tileable routing resource graph generator!

.. option:: perimeter_cb="<bool>"
  
  Allow connection blocks to appear around the blocks on the perimeter of the device (mainly I/Os). This is designed to enhance routability of I/Os on perimeter. It is also strongly recommended when a programmable clock network is required to touch clock pins on I/Os. As illustrated in :numref:`fig_perimeter_cb`, routing tracks can access three sides of each I/O when perimeter connection blocks are created. 

  **Default:** ``false``

.. warning:: When enabled, please only place outputs at one side of I/Os. For example, outputs of an I/O on the top side can only occur on the bottom side of the I/O tile. Otherwise, routability loss may be expected, leading to some pins being unreachable. Enable the ``opin2all_sides`` to recover routability loss. 

  .. _fig_perimeter_cb:
  
  .. figure:: perimeter_cb.png
     :width: 100%
     :alt: Impact of perimeter_cb
  
     Impact on routing architecture when perimeter connection blocks are : (a) disabled; (b) enabled.

  .. warning:: Do NOT enable ``perimeter_cb`` if you are not using the tileable routing resource graph generator!

.. option:: opin2all_sides="<bool>"

  Allow each output pin of a programmable block to drive the routing tracks on all the sides of its adjacent switch block (see an illustrative example in :numref:`fig_opin2all_sides`). This can improve the routability of an FPGA fabric with an increase in the sizes of routing multiplexers in each switch block. 
  
  **Default:** ``false``

  .. _fig_opin2all_sides:
  
  .. figure:: opin2all_sides.svg
     :width: 100%
     :alt: Impact of opin2all_sides
  
     Impact on routing architecture when the opin-to-all-sides: (a) disabled; (b) enabled.

  .. warning:: Do NOT enable ``opin2all_sides`` if you are not using the tileable routing resource graph generator!

.. option:: concat_wire="<bool>"

  In each switch block, allow each routing track which ends to drive another routing track on the opposite side, as such a wire can be continued in the same direction (see an illustrative example in :numref:`fig_concat_wire`). In other words, routing wires can be concatenated in the same direction across an FPGA fabric. This can improve the routability of an FPGA fabric with an increase in the sizes of routing multiplexers in each switch block. 
  
  **Default:** ``false``

  .. _fig_concat_wire:
  
  .. figure:: concat_wire.svg
     :width: 100%
     :alt: Impact of concat_wire
  
     Impact on routing architecture when the wire concatenation: (a) disabled; (b) enabled.

  .. warning:: Do NOT enable ``concat_wire`` if you are not using the tileable routing resource graph generator!

.. option:: concat_pass_wire="<bool>"

  In each switch block, allow each routing track which passes to drive another routing track on the opposite side, as such a pass wire can be continued in the same direction (see an illustrative example in :numref:`fig_concat_pass_wire`). This can improve the routability of an FPGA fabric with an increase in the sizes of routing multiplexers in each switch block. 
  
  **Default:** ``false``

  .. _fig_concat_wire:
  
  .. figure:: concat_pass_wire.svg
     :width: 100%
     :alt: Impact of concat_pass_wire
  
     Impact on routing architecture when the pass wire concatenation: (a) disabled; (b) enabled.

  .. warning:: Do NOT enable ``concat_pass_wire`` if you are not using the tileable routing resource graph generator!

A quick example to show tileable routing is enabled, other options, e.g., through channels are disabled:

.. code-block:: xml

  <layout tileable="true" through_channel="false" shrink_boundary="false" opin2all_sides="false" concat_wire="false" concat_pass_wire="false">
  </layout>

Switch Block
~~~~~~~~~~~~

``<switch_block>`` may include addition syntax to enable different connectivity for pass tracks

.. option:: sub_type="<string>"
  
  Connecting type for pass tracks in each switch block.
  The supported connecting patterns are ``subset``, ``universal`` and ``wilton``, being the same as the capability of VPR.
  If not specified, the pass tracks will have the same connecting patterns as start/end tracks, which are defined in ``type``

.. option:: sub_Fs="<int>"

  Connectivity parameter for pass tracks in each switch block. Must be a multiple of 3.
  If not specified, the pass tracks will have the same connectivity as start/end tracks, which are defined in ``fs``.

A quick example which defines a switch block
  - Starting/ending routing tracks are connected in the ``wilton`` pattern
  - Each starting/ending routing track can drive 3 other starting/ending routing tracks
  - Passing routing tracks are connected in the ``subset`` pattern
  - Each passing routing track can drive 6 other starting/ending routing tracks

.. code-block:: xml

  <device>
    <switch_block type="wilton" fs="3" sub_type="subset" sub_fs="6"/>
  </device>

Routing Segments
~~~~~~~~~~~~~~~~

When using tileable architecture, it is strongly recommended to give explicit names
for each routing segment in ``<segmentlist>``.
This is used to link ``circuit_model`` to routing segments.

A quick example which defines a length-4 uni-directional routing segment called ``L4`` :

.. code-block:: xml

  <segmentlist>
    <segment name="L4" freq="1" length="4" type="undir"/>
  </segmentlist>

.. note:: Currently, tileable architecture only supports uni-directional routing architectures.

Direct Interconnect
~~~~~~~~~~~~~~~~~~~

This section introduces extensions on the architecture description file about direct connections between programmable blocks.

Syntax
~~~~~~

The original direct connections in the directlist section are documented in :ref:`direct_interconnect`. Its description is given below:

.. code-block:: xml

  <directlist>
    <direct name="string" from_pin="string" to_pin="string" x_offset="int" y_offset="int" z_offset="int" switch_name="string"/>
  </directlist>

.. note:: These options are required

In the tileable architecture file, you may define additional attributes for each VPR's direct connection:

.. code-block:: xml

  <direct_connection>
    <direct name="string" circuit_model_name="string" interconnection_type="string" x_dir="string" y_dir="string"/>
  </direct_connection>

.. note:: these options are optional. However, if ``interconnection_type`` is set to ``inter_column`` or ``inter_row``, then ``x_dir`` and ``y_dir`` are required.

.. option:: interconnection_type="<string>"

  Available types are ``inner_column_or_row`` | ``part_of_cb`` | ``inter_column`` | ``inter_row``

  - ``inner_column_or_row`` indicates the direct connections are between tiles in the same column or row. This is the default value.
  - ``part_of_cb`` indicates the direct connections will drive routing multiplexers in connection blocks. Therefore, it is no longer a strict point-to-point direct connection.
  - ``inter_column`` indicates the direct connections are between tiles in two columns
  - ``inter_row`` indicates the direct connections are between tiles in two rows

.. note:: The following syntax is only applicable to ``inter_column`` and ``inter_row``

.. option:: x_dir="<string>"

  Available directionalities are ``positive`` | ``negative``, specifies if the next cell to connect has a bigger or lower ``x`` value.
  Considering a coordinate system where (0,0) is the origin at the bottom left and ``x`` and ``y`` are positives: 

    - x_dir="positive": 

        - interconnection_type="inter_column": a column will be connected to a column on the ``right``, if it exists.

        - interconnection_type="inter_row": the most on the ``right`` cell from a row connection will connect the most on the ``left`` cell of next row, if it exists.

    - x_dir="negative": 

        - interconnection_type="inter_column": a column will be connected to a column on the ``left``, if it exists.

        - interconnection_type="inter_row": the most on the ``left`` cell from a row connection will connect the most on the ``right`` cell of next row, if it exists.

.. option:: y_dir="<string>"

  Available directionalities are ``positive`` | ``negative``, specifies if the next cell to connect has a bigger or lower x value.
  Considering a coordinate system where (0,0) is the origin at the bottom left and `x` and `y` are positives:

    - y_dir="positive": 

        - interconnection_type="inter_column": the ``bottom`` cell of a column will be connected to the next column ``top`` cell, if it exists.

        - interconnection_type="inter_row": a row will be connected on an ``above`` row, if it exists.

    - y_dir="negative": 

        - interconnection_type="inter_column": the ``top`` cell of a column will be connected to the next column ``bottom`` cell, if it exists.

        - interconnection_type="inter_row": a row will be connected on a row ``below``, if it exists.

Enhanced Connection Block
~~~~~~~~~~~~~~~~~~~~~~~~~

A direct connection can also drive routing multiplexers of connection blocks. When such connection occurs in a connection block, it is called an enhanced connection block.
:numref:`fig_ecb` illustrates the difference between a regular connection block and an enhanced connection block.

.. _fig_ecb:

.. figure:: ecb.png

    Enhanced connection block vs. Regular connection block

In such scenario, the type ``part_of_cb`` is required.

.. warning:: Restrictions may be applied when building the direct connections as part of a connection block. 

Direct connections can be inside a tile or across two tiles. Currently, across more than two tiles are not supported!
:numref:`fig_ecb_allowed_direct_connection` illustrates the region (in red) where any input pin is allowed to be driven by any output pin.

.. _fig_ecb_allowed_direct_connection:

.. figure:: ecb_allowed_direct_connection.png

    Allowed connections inside a tile for enhanced connection block (see the highlighted region)

:numref:`fig_ecb_allowed_direct_connection_inner_tile_example` shows a few feedback connections which can be built inside connection blocks. Note that feedback connections are fully allowed between any pins on the same side of a programmable block.

.. _fig_ecb_allowed_direct_connection_inner_tile_example:

.. figure:: ecb_allowed_direct_connection_inner_tile_example.png

    Example of feedback connections inside a tile for enhanced connection block

For instance, a non-tileable VPR architecture defines:

.. code-block:: xml

  <directlist>
    <!-- Add 2 inputs to the routing multiplexers inside a connection block which drives pin 'clb.I_top[0]' -->
    <direct name="feedback" from_pin="clb.O_top[0:0]" to_pin="clb.I_top[0:0]" x_offset="0" y_offset="0" z_offset="0"/>
    <direct name="feedback" from_pin="clb.O_top[1:1]" to_pin="clb.I_top[0:0]" x_offset="0" y_offset="0" z_offset="0"/>
  </directlist>

:numref:`fig_ecb_allowed_direct_connection_inter_tile_example` shows a few inter-tile connections which can be built inside connection blocks. Note that inter-tile connections are subjected to the restrictions depicted in :numref:`fig_ecb_allowed_direct_connection`

.. _fig_ecb_allowed_direct_connection_inter_tile_example:

.. figure:: ecb_allowed_direct_connection_inter_tile_example.png

    Example of connections across two tiles for enhanced connection block

:numref:`fig_ecb_forbid_direct_connection_example` illustrates some inner-tile and inter-tile connections which are not allowed. Note that feedback connections across different sides are restricted! 

.. _fig_ecb_forbid_direct_connection_example:

.. figure:: ecb_forbid_direct_connection_example.png

    Restrictions on building direct connections as part of a connection block

Inter-tile Connections
~~~~~~~~~~~~~~~~~~~~~~

For this example, we will study a scan-chain implementation. The description could be:

In a non-tileable architecture:

.. code-block:: xml

  <directlist>
    <direct name="scff_chain" from_pin="clb.sc_out" to_pin="clb.sc_in" x_offset="0" y_offset="-1" z_offset="0"/>
  </directlist>

In a tileable architecture:

.. code-block:: xml

  <direct_connection>
    <direct name="scff_chain" interconnection_type="column" x_dir="positive" y_dir="positive"/>
  </direct_connection>

:numref:`fig_p2p_exple` is the graphical representation of the above scan-chain description on a 4x4 FPGA.

.. _fig_p2p_exple:

.. figure:: point2point_example.png

    An example of scan-chain implementation


In this figure, the red arrows represent the initial direct connection. The green arrows represent the point to point connection to connect all the columns of CLB.

A point to point connection can be applied in different ways than showed in the example section. To help the designer implement their point to point connection, a truth table with our new parameters is provided below.

:numref:`fig_p2p_trtable` provides all possible variable combination and the connection it will generate.

.. _fig_p2p_trtable:

.. figure:: point2point_truthtable.png

    Point to point truth table

VIB Architecture
~~~~~~~~~~~~~~~~

.. include:: VIB.rst
