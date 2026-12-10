#pragma once

#define IDI_NOTFAR          101
#define IDD_RENAME          102
#define IDC_STEM            110
#define IDC_EXTENSION       111
#define IDC_START           112
#define IDC_STEP            113
#define IDC_DIGITS          114
#define IDC_PREVIEW         115
#define IDC_RENAME_STATUS   116
#define IDC_RENAME_PROGRESS 117

#define IDC_STEM_LABEL      120
#define IDC_EXTENSION_LABEL 121
#define IDC_START_LABEL     122
#define IDC_STEP_LABEL      123
#define IDC_DIGITS_LABEL    124
#define IDC_MASK_HELP       125

#define IDD_FILE_RENAME     130
#define IDC_FILENAME        131
#define IDC_FILENAME_LABEL  132

#define IDD_TEXT_VIEW       140
#define IDC_DOCUMENT_TEXT   141

#define IDD_PATH_PROMPT     150
#define IDC_BROWSE_FOLDER   151
#define IDD_COPY_PROMPT     152
#define IDC_COPY_PERMISSIONS 153

#define IDD_FOLDER_PICKER   160
#define IDC_FOLDER_DRIVE    161
#define IDC_FOLDER_PATH     162
#define IDC_FOLDER_UP       163
#define IDC_FOLDER_LIST     164
#define IDC_FOLDER_STATUS   165
#define IDC_FOLDER_OPEN     166

// One source for the About window and PE version strings.
#define NOTFAR_VERSION_NUMBER 1,6,0,0
#define NOTFAR_VERSION "1.6.0"
#define NOTFAR_WIDEN_IMPL(x) L##x
#define NOTFAR_WIDEN(x) NOTFAR_WIDEN_IMPL(x)
#define NOTFAR_VERSION_W NOTFAR_WIDEN(NOTFAR_VERSION)

#define IDD_ABOUT           170
#define IDC_ABOUT_TITLE     171
#define IDC_ABOUT_DETAILS   172
#define IDC_ABOUT_LICENSE   173
#define IDR_LICENSE         201
