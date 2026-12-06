Documenting VTR Code with Doxygen
=================================

VTR uses Doxygen and Sphinx for generating code documentation. Doxygen is used
to parse a codebase, extract code comments, and save them into an XML file.
The XML is then read by the Sphinx Breathe plugin, which converts it
to an HTML available publicly in the project documentation. The documentation
generated with Sphinx can be found in the API Reference section.

This note presents how to check whether Doxygen can parse code comments
and how to add them to the API Reference. To read more about the tool,
visit the official `Doxygen documentation`_.

Documenting Code
----------------

The rules for writing Doxygen comments are part of the coding style in `doc/agents/coding.md`_.

Validation of Doxygen Comments (Updating API Reference)
-------------------------------------------------------

Validation of Doxygen code comments might be time-consuming since it
requires setting the whole Doxygen project using Doxygen configuration
files (doxyfiles). One solution to that problem is to use the configuration
created for generating the official VTR documentation. The following steps
will show you how to add new code comments to the Sphinx API Reference,
available in the VTR documentation:

#. Ensure that the documented project has a doxyfile, and it is added to
   breathe configuration. All the doxyfiles used by the Sphinx documentation
   are placed in ``<vtr_root>/doc/_doxygen`` (For details, check
   :doc:`Sphinx API Documentation for C/C++ Projects <c_api_doc>`)
   This will ensure that Doxygen XMLs will be created for that project
   during the Sphinx documentation building process.

#. Check that the ``<vtr_root>/doc/src/api/<project_name>`` directory with
   a ``index.rst`` file exists. If not, create both the directory and the
   index file. Here is an example of the ``index.rst`` file for the VPR project.

   .. code-block:: rst

      VPR API
      =======

      .. toctree::
         :maxdepth: 1

         contexts
         netlist

   .. note::

      Do not forget about adding the index file title. The ``====`` marks
      should be of the same length as the title.

#. Create a RST file, which will contain the references to the Doxygen
   code comments. Sphinx uses the Breathe plugin for extracting Doxygen
   comments from the generated XML files. The simplest check can be done by
   dumping all the Doxygen comments from the single file with
   a ``..doxygenfile ::`` directive.

   Assuming that your RST file name is ``myrst.rst``, and you created it to check
   the Doxygen comments in the ``mycode.cpp`` file within the ``vpr`` project,
   the contents of the file might be the following:

   .. code-block:: rst

      =====
      MyRST
      =====

      .. doxygenfile:: mycode.cpp
         :project: vpr

   .. note::

      A complete list of Breathe directives can be found in the
      `Breathe documentation`_

#. Add the newly created RST file to the ``index.rst``. In this example, that
   will lead to the following change in the ``index.rst``:

   .. code-block:: rst

      VPR API
      =======

      .. toctree::
         :maxdepth: 1

         contexts
         netlist
         myrst

#. Generate the Sphinx documentation by using ``make html`` command inside
   the ``<vtr_root>/doc/`` directory.

#. The new section should be available in the API Reference. To verify that
   open the ``<vtr_root>/doc/_build/html/index.html`` with your browser and
   check the API Reference section. If the introduced code comments are
   unavailable, you can analyze the Sphinx build log.

Additional Resources
--------------------

- `Doxygen documentation`_
- `Breathe documentation`_

.. _Breathe documentation: https://breathe.readthedocs.io/en/latest/
.. _Doxygen documentation: https://www.doxygen.nl/index.html
.. _doc/agents/coding.md: https://github.com/verilog-to-routing/vtr-verilog-to-routing/blob/master/doc/agents/coding.md
