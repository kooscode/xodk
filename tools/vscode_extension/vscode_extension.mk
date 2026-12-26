# XODK's VS Code extension (tools/vscode_extension, TypeScript): compiled with TypeScript from npm (the versions in
# package-lock.json, fetched once into build/vscode_extension/node_modules), unit tested with Node's test runner, and
# packaged by make_vsix.py into build/sdk/vscode_extension/xodk.vsix, beside the SDK in the package. Included by the top Makefile:
#     make vscode_extension        the .vsix (needs Node 18 or later and npm)
#     make vscode_extension_test   its unit tests

VSCODE_EXTENSION := $(XODK)/tools/vscode_extension
VSCODE_EXTENSION_BUILD := $(XODK_BUILD)/vscode_extension
VSCODE_EXTENSION_SOURCES := $(wildcard $(VSCODE_EXTENSION)/src/*.ts)
VSCODE_EXTENSION_READY := $(VSCODE_EXTENSION_BUILD)/node_modules/.package-lock.json
VSCODE_EXTENSION_COMPILED := $(VSCODE_EXTENSION_BUILD)/out/extension.js
XODK_VSCODE_EXTENSION := $(XODK_PACKAGE)/vscode_extension/xodk.vsix

$(VSCODE_EXTENSION_READY): $(VSCODE_EXTENSION)/package.json $(VSCODE_EXTENSION)/package-lock.json
	@mkdir -p $(VSCODE_EXTENSION_BUILD)
	@echo "[ NPM  ] the extension's build tools"
	$(QUIET)cp $^ $(VSCODE_EXTENSION_BUILD)/
	$(QUIET)cd $(VSCODE_EXTENSION_BUILD) && npm ci --no-audit --no-fund --loglevel=error

$(VSCODE_EXTENSION_COMPILED): $(VSCODE_EXTENSION_SOURCES) $(VSCODE_EXTENSION)/tsconfig.json $(VSCODE_EXTENSION_READY)
	@echo "[ TSC  ] the VS Code extension"
	$(QUIET)rm -rf $(VSCODE_EXTENSION_BUILD)/out
	$(QUIET)$(VSCODE_EXTENSION_BUILD)/node_modules/.bin/tsc -p $(VSCODE_EXTENSION)

$(XODK_VSCODE_EXTENSION): $(VSCODE_EXTENSION_COMPILED) $(VSCODE_EXTENSION)/make_vsix.py $(VSCODE_EXTENSION)/README.md \
                          $(XODK)/tools/xodk/xodk.py $(XODK)/tools/xodk/isonator.py $(XODK)/LICENSES/MIT.txt $(wildcard $(VSCODE_EXTENSION)/media/*.png)
	@mkdir -p $(@D)
	@echo "[ VSIX ] xodk.vsix"
	$(QUIET)$(XODK_PYTHON) -I $(VSCODE_EXTENSION)/make_vsix.py $(VSCODE_EXTENSION) $(VSCODE_EXTENSION_BUILD)/out $(XODK)/tools/xodk/xodk.py \
	    $(XODK)/LICENSES/MIT.txt $@ >/dev/null

.PHONY: vscode_extension vscode_extension_test
vscode_extension: $(XODK_VSCODE_EXTENSION)
vscode_extension_test: $(VSCODE_EXTENSION_COMPILED)
	$(QUIET)XODK_EXTENSION_OUT=$(VSCODE_EXTENSION_BUILD)/out node --test $(VSCODE_EXTENSION)/test/*.test.js
