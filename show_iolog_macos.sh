#!/bin/sh

log stream --style compact --predicate \
  'subsystem == "com.apple.driverkit"
   OR subsystem == "com.apple.kernel"
   OR processImagePath CONTAINS "SwiftISCSIDext"
   OR processImagePath CONTAINS "com.swiftiscsi.initiator.dext.vhba"
   OR processImagePath CONTAINS "driverkitd"
   OR composedMessage CONTAINS "SwiftISCSIDext"
   OR composedMessage CONTAINS "[BRIDGE]"'

#log stream --predicate 'composedMessage CONTAINS "UserProcessParallelTask" OR composedMessage CONTAINS "UserReportHBA" OR composedMessage CONTAINS "IOBlockStorage" OR composedMessage CONTAINS "IOBreaker"' --info --debug --style compact 
#Filtering the log data using "composedMessage CONTAINS "UserProcessParallelTask" OR composedMessage CONTAINS "UserReportHBA" OR composedMessage CONTAINS "IOBlockStorage" OR composedMessage CONTAINS "IOBreaker""

