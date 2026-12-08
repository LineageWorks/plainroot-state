/**
 * @file
 * @brief Symbol visibility annotations for the State shared library.
 */

#ifndef PLAINROOT_STATE_EXPORT_H
#define PLAINROOT_STATE_EXPORT_H

#if defined _WIN32 || defined __CYGWIN__
#  ifdef PLAINROOT_STATE_BUILD
#    define PLAINROOT_STATE_API __declspec(dllexport)
#  else
#    define PLAINROOT_STATE_API __declspec(dllimport)
#  endif
#elif defined __GNUC__
#  define PLAINROOT_STATE_API __attribute__((visibility("default")))
#else
#  define PLAINROOT_STATE_API
#endif

#endif
