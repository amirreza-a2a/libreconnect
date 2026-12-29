BUILD_DIR      ?= build
ASAN_BUILD_DIR ?= build-asan
BUILD_TYPE     ?= Release
QMLLINT        ?= $(shell command -v qmllint6 || command -v /usr/lib/qt6/bin/qmllint || command -v qmllint)
LUPDATE        ?= $(shell command -v lupdate6 || command -v /usr/lib/qt6/bin/lupdate || command -v lupdate)
LRELEASE       ?= $(shell command -v lrelease6 || command -v /usr/lib/qt6/bin/lrelease || command -v lrelease)

.PHONY: help configure build run test lint a11y i18n check asan clean

help: ## Show available targets
	@grep -E '^[a-zA-Z0-9_-]+:.*?## .*$$' $(MAKEFILE_LIST) | awk 'BEGIN {FS = ":.*?## "}; {printf "  \033[36m%-12s\033[0m %s\n", $$1, $$2}'

configure: ## Configure CMake build with Ninja
	cmake -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: configure ## Build application and test suites
	cmake --build $(BUILD_DIR) --parallel

run: build ## Run LibreConnect (optional: make run ZIP="/path/to/session.zip")
	@if [ -n "$(ZIP)" ]; then \
		./$(BUILD_DIR)/libreconnect "$(ZIP)"; \
	else \
		./$(BUILD_DIR)/libreconnect; \
	fi

test: build ## Run all CTest suites headless (matches CI)
	QT_QPA_PLATFORM=offscreen ctest --test-dir $(BUILD_DIR) --output-on-failure --parallel

a11y: ## Run QML accessibility auditor and its self-test
	python3 cmake/check_qml_a11y.py --self-test
	python3 cmake/check_qml_a11y.py qml

lint: build a11y ## Run qmllint and QML accessibility checks
	@if [ -n "$(QMLLINT)" ]; then \
		$(QMLLINT) -I $(BUILD_DIR) qml/*.qml; \
	else \
		echo "Warning: qmllint not found"; \
	fi

i18n: ## Update and verify Persian translations (0 unfinished)
	$(LUPDATE) -no-obsolete src qml -ts translations/libreconnect_fa.ts
	$(LRELEASE) translations/libreconnect_fa.ts -qm /tmp/libreconnect_fa_check.qm && rm -f /tmp/libreconnect_fa_check.qm

check: build lint i18n test ## Run the full local CI gate before opening a PR

asan: ## Build and run tests with ASAN + UBSAN (matches CI)
	cmake -B $(ASAN_BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DLIBRECONNECT_ENABLE_SANITIZERS=ON
	cmake --build $(ASAN_BUILD_DIR) --parallel
	QT_QPA_PLATFORM=offscreen ASAN_OPTIONS=detect_leaks=0 ctest --test-dir $(ASAN_BUILD_DIR) --output-on-failure --parallel

clean: ## Remove build directories
	rm -rf $(BUILD_DIR) $(ASAN_BUILD_DIR)
