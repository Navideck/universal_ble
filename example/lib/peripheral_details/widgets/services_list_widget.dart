import 'package:expandable/expandable.dart';
import 'package:material_ui/material_ui.dart';
import 'package:universal_ble/universal_ble.dart';

class ServicesListWidget extends StatelessWidget {
  final List<BleService> discoveredServices;
  final bool scrollable;
  final void Function(
    BleService service,
    BleCharacteristic characteristic,
    BleDescriptor? descriptor,
  )? onTap;

  const ServicesListWidget({
    super.key,
    required this.discoveredServices,
    this.onTap,
    this.scrollable = false,
  });

  @override
  Widget build(BuildContext context) {
    return ListView.builder(
      shrinkWrap: !scrollable,
      physics: scrollable ? null : const NeverScrollableScrollPhysics(),
      itemCount: discoveredServices.length,
      itemBuilder: (BuildContext context, int index) {
        return Padding(
          padding: const EdgeInsets.all(8.0),
          child: Card(
            child: ExpandablePanel(
              // The expandable package's default header uses a legacy
              // flutter/material InkWell, which requires a legacy Material
              // ancestor. This app uses material_ui, so disable the InkWell
              // and fall back to the package's GestureDetector.
              theme: const ExpandableThemeData(useInkWell: false),
              header: Padding(
                padding: const EdgeInsets.all(8.0),
                child: Row(
                  children: [
                    const Icon(Icons.arrow_forward_ios),
                    Expanded(child: Text(discoveredServices[index].uuid)),
                  ],
                ),
              ),
              collapsed: const SizedBox(),
              expanded: Column(
                children: discoveredServices[index]
                    .characteristics
                    .map((e) => Padding(
                          padding: const EdgeInsets.all(8.0),
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              InkWell(
                                onTap: () {
                                  onTap?.call(
                                    discoveredServices[index],
                                    e,
                                    e.descriptors.isNotEmpty
                                        ? e.descriptors.first
                                        : null,
                                  );
                                },
                                child: Column(
                                  crossAxisAlignment: CrossAxisAlignment.start,
                                  children: [
                                    Row(
                                      children: [
                                        const Icon(Icons.arrow_right_outlined),
                                        Expanded(child: Text(e.uuid)),
                                      ],
                                    ),
                                    Text(
                                      "Properties: ${e.properties.map((e) => e.name)}",
                                    ),
                                  ],
                                ),
                              ),
                              if (e.descriptors.isNotEmpty) ...[
                                const SizedBox(height: 4),
                                Wrap(
                                  spacing: 6,
                                  runSpacing: 4,
                                  children: e.descriptors
                                      .map(
                                        (d) => ActionChip(
                                          avatar: const Icon(
                                            Icons.description,
                                            size: 14,
                                          ),
                                          label: Text(
                                            d.uuid,
                                            style:
                                                const TextStyle(fontSize: 11),
                                          ),
                                          onPressed: () {
                                            onTap?.call(
                                              discoveredServices[index],
                                              e,
                                              d,
                                            );
                                          },
                                        ),
                                      )
                                      .toList(),
                                ),
                              ],
                            ],
                          ),
                        ))
                    .toList(),
              ),
            ),
          ),
        );
      },
    );
  }
}
