cleanedQMAKE = $$replace(QMAKE_QMAKE, \\\\, /)
DEFINES += EXTERNAL_TESTS_QMAKE=\\\"$$cleanedQMAKE\\\"
