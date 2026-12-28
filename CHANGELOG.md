# Changelog

## 11.1.0 (unreleased)

First version:

* Routes and meshes between any number of domains, without needing the types of the data
* Plugins `std_transforms` (`TopicRename`, `Partition`, `Qos`) and `std_processors` (`Latest`)
* C interface for plugins that change data, combine it, or connect the router to something other than
  DDS. It isn't stable yet.
* Types from the other participants, IDL files or plugins
