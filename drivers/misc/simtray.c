#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

static ssize_t status_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	struct gpio_desc *gpio = dev_get_drvdata(dev);
	int value = gpiod_get_raw_value_cansleep(gpio);

	if (value < 0)
		return value;
	return scnprintf(buf, PAGE_SIZE, "%d\n", value);
}
static DEVICE_ATTR_RO(status);

static struct attribute *simtray_attrs[] = {
	&dev_attr_status.attr,
	NULL,
};
ATTRIBUTE_GROUPS(simtray);

static int simtray_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct gpio_desc *gpio;

	gpio = devm_gpiod_get(dev, "status", GPIOD_IN);
	if (IS_ERR(gpio))
		return PTR_ERR(gpio);

	platform_set_drvdata(pdev, gpio);
	return devm_device_add_groups(dev, simtray_groups);
}

static const struct of_device_id simtray_of_match[] = {
	{ .compatible = "xiaomi,simtray-status", },
	{},
};
MODULE_DEVICE_TABLE(of, simtray_of_match);

static struct platform_driver simtray_status_driver = {
	.driver = {
		.name = "simtray-status",
		.of_match_table = simtray_of_match,
	},
	.probe = simtray_probe,
};

module_platform_driver(simtray_status_driver);
MODULE_AUTHOR("Tao Jun<taojun@xiaomi.com>");
MODULE_DESCRIPTION("Xiaomi SIM tray status");
MODULE_LICENSE("GPL");
